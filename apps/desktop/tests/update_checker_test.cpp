#include "update_checker.h"
#include "updater/update_core.h"
#include "updater/download_routes.h"
#include <nlohmann/json.hpp>

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
using crossdesk::UpdateChecker;
using crossdesk::VersionInfo;
using Status = UpdateChecker::Status;
using TimePoint = UpdateChecker::TimePoint;

bool Expect(const char* name, bool condition) {
  if (!condition) {
    std::cerr << "Failed: " << name << '\n';
  }
  return condition;
}

bool Complete(UpdateChecker& checker, TimePoint now) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    if (checker.Poll(now)) {
      return true;
    }
    std::this_thread::sleep_for(1ms);
  }
  return Expect("worker finishes without blocking UI polling", false);
}

bool TestAsyncAndSchedule() {
  std::promise<void> release;
  const auto gate = release.get_future().share();
  std::promise<void> started;
  auto started_future = started.get_future();
  std::atomic<int> calls{0};
  UpdateChecker checker("1.0.0", [&]() -> crossdesk::UpdateCheckResult {
    if (++calls == 1) {
      started.set_value();
      gate.wait();
    }
    return VersionInfo{"1.0.0"};
  });
  const TimePoint now{};
  bool ok = Expect("initial state has no result", !checker.latest());
  checker.Poll(now);
  ok &= Expect("startup check starts asynchronously",
               checker.status() == Status::Checking &&
                   started_future.wait_for(5s) == std::future_status::ready);
  ok &= Expect("manual request shares running startup check",
               !checker.RequestCheck(now));
  checker.Poll(now + 8h);
  ok &= Expect("overdue timer cannot overlap active request", calls == 1);
  release.set_value();
  ok &= Complete(checker, now);
  ok &= Expect(
      "successful current version result",
      checker.status() == Status::UpToDate && !checker.update_available());
  checker.Poll(now + 6h - 1ms);
  ok &=
      Expect("no check before six hours", checker.status() == Status::UpToDate);
  checker.Poll(now + 6h);
  ok &= Complete(checker, now + 6h);
  ok &= Expect("periodic check runs once", calls == 2);
  // Simulate the process receiving no ticks while the machine is asleep.
  checker.Poll(now + 20h);
  ok &= Complete(checker, now + 20h);
  ok &= Expect("wake starts one overdue check without replaying missed checks",
               calls == 3);
  ok &= Expect("manual check bypasses six-hour interval",
               checker.RequestCheck(now + 20h + 1min));
  ok &= Complete(checker, now + 20h + 1min);
  checker.Stop();
  checker.Poll(now + 48h);
  ok &= Expect("stopped checker cannot restart",
               !checker.RequestCheck(now + 48h) && calls == 4);
  return ok;
}

bool TestRetryAndCachedResult() {
  int calls = 0;
  UpdateChecker checker(
      "1.3.5-1-20260529", [&]() -> crossdesk::UpdateCheckResult {
        ++calls;
        if (calls <= 4 || calls == 7) {
          return crossdesk::UpdateCheckError::Failed;
        }
        if (calls == 5) {
          return VersionInfo{"1.3.5", "Patch release", "Fixes", "2026-05-29",
                             2};
        }
        if (calls == 6) {
          throw std::runtime_error("simulated network failure");
        }
        return VersionInfo{"1.3.5", "", "", "", 1};
      });
  TimePoint now{};
  checker.Poll(now);
  bool ok = Complete(checker, now);
  ok &= Expect("startup failure is not up to date",
               checker.status() == Status::Failed && !checker.latest());
  for (const auto delay : {5min, 30min, 60min, 60min}) {
    checker.Poll(now + delay - 1ms);
    ok &= Expect("failure does not retry early",
                 checker.status() == Status::Failed);
    now += delay;
    checker.Poll(now);
    ok &= Complete(checker, now);
  }
  ok &= Expect("metadata patch detects update after retries",
               checker.status() == Status::Available &&
                   checker.update_available() && calls == 5);
  checker.RequestCheck(now + 1min);
  now += 1min;
  ok &= Complete(checker, now);
  ok &= Expect("exception is a failure and preserves previous update details",
               checker.status() == Status::Failed &&
                   checker.update_available() && checker.latest() &&
                   checker.latest()->release_name == "Patch release" &&
                   checker.latest()->release_notes == "Fixes" &&
                   checker.latest()->patch == 2);
  checker.Poll(now + 5min - 1ms);
  ok &= Expect("successful check resets backoff",
               checker.status() == Status::Failed);
  now += 5min;
  checker.Poll(now);
  ok &= Complete(checker, now);
  ok &= Expect("retry is due five minutes after failure", calls == 7);
  checker.RequestCheck(now + 1min);
  ok &= Complete(checker, now + 1min);
  ok &= Expect("new successful result replaces stale metadata",
               checker.status() == Status::UpToDate &&
                   !checker.update_available() &&
                   checker.latest()->release_notes.empty() &&
                   checker.latest()->patch == 1);
  return ok;
}

bool TestStopDuringFetch() {
  std::atomic<bool> finished{false};
  UpdateChecker checker("1.0.0", [&]() -> crossdesk::UpdateCheckResult {
    std::this_thread::sleep_for(10ms);
    finished = true;
    return VersionInfo{"2.0.0"};
  });
  checker.RequestCheck();
  checker.Stop();
  return Expect("shutdown joins the worker and discards pending UI results",
                finished && !checker.Poll() && !checker.latest() &&
                    !checker.RequestCheck());
}

bool TestForkPackages() {
  using namespace crossdesk::updater;
  using json = nlohmann::json;
  const auto tag = std::string(crossdesk::kForkReleasesUrl) + "/tag/v1.7.13.4";
  const auto base = std::string(crossdesk::kForkReleasesUrl) + "/download/v1.7.13.4/";
  const std::string deb = "crossdesk-linux-amd64-1.7.13.4.deb";
  const std::string zip = "crossdesk-win-x64-portable-1.7.13.4.zip";
  const std::string exe = "crossdesk-win-x64-1.7.13.4.exe";
  json manifest{{"tag_name", "v1.7.13.4"}, {"assets", json::array()}};
  for (const auto& filename : {deb, zip, exe}) {
    manifest["assets"].push_back({{"name", filename}, {"browser_download_url", base + filename}});
  }
  const json windows{{"payload", R"({"version":"1.7.13.4"})"}, {"signature", "windows"}};
  json wrapper = windows;
  wrapper["linux-amd64"] = {{"payload", windows.at("payload")}, {"signature", "linux"}};
  manifest["body"] = "Notes\n\n<!-- crossdesk-windows-update: " + wrapper.dump() + " -->";
  const auto win = crossdesk::ParseForkRelease(manifest.dump(), "windows-x64");
  const auto linux_install = crossdesk::ParseForkRelease(manifest.dump(), "linux-amd64");
  const auto portable = crossdesk::ParseForkRelease(manifest.dump(), "windows-x64-portable");
  bool ok = Expect("one GitHub release selects the matching package, including older clients",
      win && linux_install && portable && win->download_url == base + exe &&
      crossdesk::IsNewerVersion("1.7.7.2", win->version) &&
      !crossdesk::IsNewerVersion("1.7.13.4", win->version) &&
      linux_install->download_url == base + deb && portable->download_url == base + zip &&
      json::parse(win->update_envelope).at("signature") == "windows" &&
      json::parse(linux_install->update_envelope).at("signature") == "linux" &&
      portable->update_envelope.empty() && portable->release_notes == "Notes");
  manifest["assets"][0]["browser_download_url"] = "https://example.org/" + deb;
  ok &= Expect("unrelated URLs and missing assets only offer the fork release page",
               DownloadUrl(manifest, "linux-amd64", "1.7.13.4") == tag &&
               DownloadUrl(manifest, "linux-arm64", "1.7.13.4") == tag);
  Artifact package{"windows-x64", "1.7.13.4", exe, base + exe};
  ok &= Expect("GitHub accepts only the exact release and filenames", IsForkPackage(package));
  const std::string mirror = "https://updates.example.org/crossdesk-updates/";
  package.mirror = mirror + exe;
  ok &= Expect("an optional signed Windows mirror must serve the same filename", IsForkPackage(package));
  for (auto invalid : {"http://example.org/crossdesk-updates/", "https://bad@example.org/crossdesk-updates/",
                       "https://example.org/other/", "https://example.org/crossdesk-updates/../",
                       "https://example.org/?/crossdesk-updates/", "https:///crossdesk-updates/"}) {
    package.mirror = invalid + exe;
    ok &= Expect("reject malformed mirror locations", !IsForkPackage(package));
  }
  package.mirror = mirror + "other.exe";
  ok &= Expect("reject another Windows filename", !IsForkPackage(package));
  Artifact linux_package{"linux-amd64", "1.7.13.4", deb, base + deb};
  linux_package.mirror = mirror + deb;
  ok &= Expect("the mirror is Windows only", !IsForkPackage(linux_package));
  package.mirror = mirror + exe;
  crossdesk::HttpProxyRoute route;
  route.automatic = true;
  auto routes = DownloadRoutes(package, route);
  ok &= Expect("no system proxy still compares the mirror with direct GitHub",
               routes.size() == 2 && routes[0] == Source::Direct && routes[1] == Source::Mirror);
  route.url = "http://127.0.0.1:18088";
  routes = DownloadRoutes(package, route);
  ok &= Expect("automatic mode includes the system route", routes.size() == 3);
  ChooseSource(routes, Source::Mirror);
  ok &= Expect("fast mirror wins, a broken mirror can switch to GitHub",
               routes.front() == Source::Mirror && NextSource(routes) && routes.front() != Source::Mirror);
  ChooseSource(routes, Source::Configured);
  ok &= Expect("fast proxy wins and each fallback is used at most once",
               routes.front() == Source::Configured && NextSource(routes) &&
               routes.front() == Source::Direct && !NextSource(routes));
  route.automatic = false;
  routes = DownloadRoutes(package, route);
  ok &= Expect("no bypass of explicit proxy", routes.size() == 1 &&
               routes.front() == Source::Configured && !NextSource(routes));
  route.url.clear();
  ok &= Expect("an explicit environment route also stays pinned", DownloadRoutes(package, route).size() == 1);
  package.mirror.clear();
  route.automatic = true;
  ok &= Expect("older GitHub-only releases require no probe without a proxy",
               DownloadRoutes(package, route).size() == 1);
  package.url = "https://downloads.crossdesk.cn/" + exe;
  ok &= Expect("the original CDN is not an installer source", !IsForkPackage(package));
  package.url = base + exe + "?mirror=1";
  ok &= Expect("the package URL must match the signed version", !IsForkPackage(package));
  ok &= Expect("redirects stay within GitHub release storage",
      IsGithubAssetLocation("https://release-assets.githubusercontent.com/asset?data=1") &&
      IsGithubAssetLocation("https://objects.githubusercontent.com/asset") &&
      !IsGithubAssetLocation("http://objects.githubusercontent.com/asset") &&
      !IsGithubAssetLocation("https://objects.githubusercontent.com.example.org/asset") &&
      !IsGithubAssetLocation("https://objects.githubusercontent.com@example.org/asset"));
  return ok;
}

}  // namespace

int main() {
  bool ok = TestAsyncAndSchedule();
  ok &= TestForkPackages();
  ok &= TestRetryAndCachedResult();
  ok &= TestStopDuringFetch();
  const auto release = crossdesk::ParseForkRelease(
      R"({"tag_name":"v1.7.6.1","name":"CrossDesk 1.7.6.1","body":"Fixes","html_url":"https://example.com"})");
  ok &= Expect("fork release has the exact version and a trusted download page",
      release && release->version == "1.7.6.1" &&
      release->download_url == "https://github.com/fortruelove/crossdesk/releases/tag/v1.7.6.1" &&
      release->update_envelope.empty() &&
      crossdesk::IsNewerVersion("1.7.6", release->version));
  ok &= Expect("reject unrelated and prerelease tags",
      !crossdesk::ParseForkRelease(R"({"tag_name":"ios-v1.7.7"})") &&
      !crossdesk::ParseForkRelease(R"({"tag_name":"v1.7.7-rc.1"})") &&
      !crossdesk::ParseForkRelease(R"({"tag_name":"v1.7.7","prerelease":true})"));
  const auto signed_release = crossdesk::ParseForkRelease(
      R"({"tag_name":"v1.7.7.2","body":"Fixes\r\n\r\n<!-- crossdesk-windows-update: {\"payload\":\"{\\\"version\\\":\\\"1.7.7.2\\\"}\",\"signature\":\"test\"} -->\r\n"})", "windows-x64");
  ok &= Expect("supply the signed installer envelope without displaying it as release notes",
      signed_release && signed_release->release_notes == "Fixes" &&
      !signed_release->update_envelope.empty());
  const auto mismatched_release = crossdesk::ParseForkRelease(
      R"({"tag_name":"v1.7.7.3","body":"Fixes\n\n<!-- crossdesk-windows-update: {\"payload\":\"{\\\"version\\\":\\\"1.7.7.2\\\"}\",\"signature\":\"test\"} -->"})", "windows-x64");
  ok &= Expect("keep manual download when the envelope version does not match the tag",
      mismatched_release && mismatched_release->release_notes == "Fixes" &&
      mismatched_release->update_envelope.empty());
  return ok ? 0 : 1;
}
