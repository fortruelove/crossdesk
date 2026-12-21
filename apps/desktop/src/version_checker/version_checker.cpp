/*
 * @Author: DI JUNKUN
 * @Date: 2025-11-11
 * Copyright (c) 2025 by DI JUNKUN, All Rights Reserved.
 */

#include "version_checker.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include "network/https_request.h"
#include "rd_log.h"
#include "updater/update_core.h"
#ifndef __OHOS__
#include "updater/update_platform.h"
#endif

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace crossdesk {

namespace {

using namespace std::chrono_literals;

size_t AppendManifest(char* data, size_t size, size_t count, void* context) {
  auto& body = *static_cast<std::string*>(context);
  constexpr size_t kMaxManifestBytes = 1024 * 1024;
  if (size != 1 || count > kMaxManifestBytes - body.size()) return 0;
  try {
    body.append(data, count);
    return count;
  } catch (...) {
    return 0;
  }
}

bool CanRetryVersionRequest(CURLcode code, long status) {
  if (code == CURLE_HTTP_RETURNED_ERROR) {
    return status == 408 || status == 500 || status == 502 ||
           status == 503 || status == 504;
  }
  return code == CURLE_COULDNT_RESOLVE_HOST || code == CURLE_COULDNT_RESOLVE_PROXY ||
         code == CURLE_COULDNT_CONNECT || code == CURLE_OPERATION_TIMEDOUT ||
         code == CURLE_SSL_CONNECT_ERROR || code == CURLE_SEND_ERROR ||
         code == CURLE_RECV_ERROR || code == CURLE_GOT_NOTHING ||
         code == CURLE_PARTIAL_FILE || code == CURLE_HTTP2 ||
         code == CURLE_HTTP2_STREAM;
}

void LogRequestFailure(CURL* request, int attempt, CURLcode code, long status,
                       size_t received) {
  long connect_status = 0;
  curl_easy_getinfo(request, CURLINFO_HTTP_CONNECTCODE, &connect_status);
  // Elapsed times from the start of the request. A stalled TLS handshake
  // and a stalled body both return CURLE_OPERATION_TIMEDOUT.
  auto elapsed_ms = [request](CURLINFO milestone) {
    curl_off_t us = 0;
    curl_easy_getinfo(request, milestone, &us);
    return us / 1000;
  };
  LOG_WARN("Failed to fetch GitHub release: attempt={}, curl={} ({}), CONNECT={}, "
           "HTTP={}, bytes={}, tcp_ms={}, tls_ms={}, total_ms={}",
           attempt, static_cast<int>(code), curl_easy_strerror(code), connect_status,
           status, received, elapsed_ms(CURLINFO_CONNECT_TIME_T),
           elapsed_ms(CURLINFO_APPCONNECT_TIME_T), elapsed_ms(CURLINFO_TOTAL_TIME_T));
}

#if defined(__linux__) && !defined(__OHOS__)
bool PathExists(const std::string& path) {
  if (path.empty()) {
    return false;
  }

  std::error_code ec;
  return std::filesystem::exists(path, ec);
}

std::string GetEnvPathIfExists(const char* key) {
  const char* value = std::getenv(key);
  if (!value) {
    return "";
  }

  const std::string path = value;
  return PathExists(path) ? path : "";
}

std::string FindFirstExistingPath(
    const std::vector<std::string>& candidates) {
  for (const auto& candidate : candidates) {
    if (PathExists(candidate)) {
      return candidate;
    }
  }
  return "";
}

bool ConfigureLinuxCaCerts(CURL* request) {
  const std::string ca_file = [&]() {
    const std::string env_path = GetEnvPathIfExists("SSL_CERT_FILE");
    if (!env_path.empty()) {
      return env_path;
    }

    return FindFirstExistingPath({
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/cert.pem",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
    });
  }();

  const std::string ca_dir = [&]() {
    const std::string env_path = GetEnvPathIfExists("SSL_CERT_DIR");
    if (!env_path.empty()) {
      return env_path;
    }

    return FindFirstExistingPath({
        "/etc/ssl/certs",
        "/etc/pki/tls/certs",
        "/etc/openssl/certs",
    });
  }();

  return (ca_file.empty() ||
          curl_easy_setopt(request, CURLOPT_CAINFO, ca_file.c_str()) == CURLE_OK) &&
         (ca_dir.empty() ||
          curl_easy_setopt(request, CURLOPT_CAPATH, ca_dir.c_str()) == CURLE_OK);
}
#endif

constexpr std::string_view kWindowsUpdateMarker = "<!-- crossdesk-windows-update: ";

std::string TakeUpdateEnvelope(std::string& notes, std::string_view version,
                               const std::string& platform) {
  const auto start = notes.rfind(kWindowsUpdateMarker);
  const auto end = notes.find_last_not_of(" \t\r\n");
  if (start == std::string::npos || (start != 0 && notes[start - 1] != '\n') ||
      end < start + kWindowsUpdateMarker.size() + 3 ||
      notes.compare(end - 3, 4, " -->") != 0) return {};

  const auto begin = start + kWindowsUpdateMarker.size();
  auto envelope = notes.substr(begin, end - 3 - begin);
  const auto last_note = start == 0 ? std::string::npos :
      notes.find_last_not_of(" \t\r\n", start - 1);
  notes.resize(last_note == std::string::npos ? 0 : last_note + 1);
  if (envelope.size() > 65536 || envelope.find_first_of("\r\n") != std::string::npos)
    return {};
  try {
    // 1.7.7.2 reads the Windows signature at the top level of the last line.
    // Other packages carry their own independently signed payload.
    auto wrapper = nlohmann::json::parse(envelope);
    if (platform != "windows-x64") {
      if (platform != "linux-amd64" || !wrapper.contains(platform)) return {};
      envelope = wrapper.at(platform).dump();
      wrapper = nlohmann::json::parse(envelope);
    }
    const auto payload = nlohmann::json::parse(wrapper.at("payload").get<std::string>());
    if (payload.at("version").get_ref<const std::string&>() == version) return envelope;
  } catch (const nlohmann::json::exception&) {}
  return {};
}

}  // namespace

std::optional<VersionInfo> ParseForkRelease(std::string_view response) {
#if defined(__OHOS__)
  return ParseForkRelease(response, {});
#else
  return ParseForkRelease(response, updater::PlatformKey(updater::ExecutablePath(),
#if CROSSDESK_PORTABLE
                                                          true
#else
                                                          false
#endif
  ));
#endif
}

std::optional<VersionInfo> ParseForkRelease(std::string_view response, const std::string& platform) {
  try {
    const auto release = nlohmann::json::parse(response);
    if (!release.is_object() || release.value("draft", false) ||
        release.value("prerelease", false)) return std::nullopt;
    const auto tag = release.value("tag_name", std::string{});
    if (tag.empty() || tag.front() != 'v') return std::nullopt;
    const auto numeric = std::string_view(tag).substr(1);
    const auto dots = std::count(numeric.begin(), numeric.end(), '.');
    if (dots < 2 || dots > 3 || numeric.find_first_not_of("0123456789.") != std::string_view::npos)
      return std::nullopt;
    auto info = ParseVersionInfo({{"version", tag},
                                  {"releaseName", release.value("name", std::string{})},
                                  {"releaseNotes", release.value("body", std::string{})}});
    if (info) {
#ifndef __OHOS__
      info->download_url = updater::DownloadUrl(release, platform, info->version);
#else
      info->download_url = std::string(kForkReleasesUrl) + "/tag/" + tag;
#endif
      info->update_envelope = TakeUpdateEnvelope(info->release_notes, info->version, platform);
    }
    return info;
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
}

UpdateCheckResult CheckUpdateViaProxy(const HttpProxyRoute& proxy) {
  if (!proxy.valid || !InitializeCurl()) return UpdateCheckError::Failed;
  using Clock = std::chrono::steady_clock;
  const auto url = std::string("https://") + kUpdateServerHost +
                   "/repos/fortruelove/crossdesk/releases/latest";
  // Give a stalled connection one fresh attempt within the original budget.
  // The small API request has a different bottleneck from release assets.
  // Prefer the local network over a shared proxy's API quota, then try the
  // detected proxy on a transient failure. Explicit selections stay pinned.
  auto route = proxy;
  if (route.automatic) route.url.clear();
  const auto deadline = Clock::now() + 15s;
  for (int attempt = 1; attempt <= 2; ++attempt) {
    const auto remaining =
        std::chrono::duration_cast<std::chrono::seconds>(deadline - Clock::now());
    if (remaining < 1s) break;
    const auto timeout = attempt == 1 ? 8s : remaining;
    // Discard any incomplete body before retrying on a new connection.
    std::string body;
    auto request = MakeHttpsRequest(route, url, false, static_cast<long>(timeout.count()));
    auto* c = request.get();
    if (!c || curl_easy_setopt(c, CURLOPT_USERAGENT, "CrossDesk") != CURLE_OK ||
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, AppendManifest) != CURLE_OK ||
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &body) != CURLE_OK) {
      LOG_WARN("Cannot configure GitHub release request");
      return UpdateCheckError::Failed;
    }
#if defined(__linux__) && !defined(__OHOS__)
    if (!ConfigureLinuxCaCerts(c)) return UpdateCheckError::CertificateVerification;
#endif

    const auto code = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (code == CURLE_OK && status == 200) {
      if (auto info = ParseForkRelease(body)) {
        LOG_INFO("Latest fork release: {}", info->version);
        return std::move(*info);
      }
      LOG_WARN("Invalid desktop release on GitHub");
      return UpdateCheckError::Failed;
    }

    LogRequestFailure(c, attempt, code, status, body.size());
    if (code == CURLE_PEER_FAILED_VERIFICATION || code == CURLE_SSL_CACERT_BADFILE) {
      return UpdateCheckError::CertificateVerification;
    }
    curl_off_t retry_after = 0;
    curl_easy_getinfo(c, CURLINFO_RETRY_AFTER, &retry_after);
    if (attempt == 2 || retry_after > 0 || !CanRetryVersionRequest(code, status)) break;
    if (route.automatic) route = proxy;
    std::this_thread::sleep_for(250ms);
  }
  return UpdateCheckError::Failed;
}

UpdateCheckResult CheckUpdate() { return CheckUpdateViaProxy({}); }

}  // namespace crossdesk
