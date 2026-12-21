#include "config_center.h"
#include "rd_log.h"
#include "updater/update_core.h"
#include "version_checker.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

#ifdef _WIN32
#include "platform/windows/service/autostart_control.h"

// The fixture must never inspect or change the installed system service.
namespace crossdesk {
bool SupportsServiceAutostart() { return false; }
bool IsServiceAutostartEnabled() { throw std::logic_error("unexpected service query"); }
bool ServiceAutostartMatches(bool) { throw std::logic_error("unexpected service query"); }
bool SetServiceAutostart(bool, std::string&, const std::function<bool(std::string&)>&) {
  throw std::logic_error("unexpected service change");
}
}  // namespace crossdesk
#endif

static bool Expect(const char* name, bool condition) {
  if (!condition) std::cerr << "Failed: " << name << '\n';
  return condition;
}

#ifdef _WIN32
// Optional end-to-end check. Never execute the installer or read user config.
static bool LiveUpdate(crossdesk::HttpProxyRoute route, const std::filesystem::path& dir) {
  using namespace crossdesk::updater;
  const auto file = dir / "installer.partial";
  bool ok = false;
  try {
    const auto result = crossdesk::CheckUpdateViaProxy(route);
    const auto* release = std::get_if<crossdesk::VersionInfo>(&result);
    if (!release) throw std::runtime_error("GitHub update check failed");
    const auto package = VerifyEnvelope(release->update_envelope, PublicKey(), "windows-x64", "0.0.0");
    std::cout << "Verified " << package.version << ", system proxy=" << !route.url.empty()
              << ", signed mirror=" << !package.mirror.empty() << std::endl;
    std::atomic<int> progress{0};
    const std::atomic<bool> cancel{false};
    const auto start = std::chrono::steady_clock::now();
    DownloadPackage(package, file, progress, cancel, route,
                    {{}, [](const std::string& line) { std::cout << line << std::endl; }});
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    std::cout << "Verified " << package.size << " bytes in " << elapsed.count() << " s\n";
    ok = progress == 100 && package.version == release->version;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    crossdesk::get_logger()->flush();
    std::ifstream log(dir / "logs" / "latest.log");
    for (std::string line; std::getline(log, line); ) {
      const auto start = line.find("Failed to fetch GitHub release:");
      if (start != line.npos) std::cerr << line.substr(start) << '\n';
    }
  }
  std::filesystem::remove(file);
  std::filesystem::remove(dir / "installer.partial.parts");
  return ok;
}
#endif

int main(int argc, char** argv) {
  using crossdesk::ConfigCenter;
  namespace fs = std::filesystem;
  const auto test_dir = fs::temp_directory_path() / ("crossdesk-routing-" + crossdesk::updater::RandomId());
  if (!fs::create_directory(test_dir)) return 1;
  const auto file = test_dir / "config.ini";
  bool ok = true;
#ifdef _WIN32
  // Simulate a launch from Explorer without a terminal's proxy environment.
  _putenv_s("HTTPS_PROXY", "");
  _putenv_s("NO_PROXY", "");
#endif
  const auto logs = test_dir / "logs";
  crossdesk::InitLogger(logs, crossdesk::LOGGER_NAME, true);
  crossdesk::get_logger()->flush();
  ok &= Expect("main instance writes the latest log",
               fs::is_regular_file(logs / "latest.log") && fs::file_size(logs / "latest.log") > 0);
  {
    ConfigCenter clean(file, ConfigCenter::LoadMode::ReadOnly);
    ok &= Expect("new installs use official signaling with empty custom fields",
                 !clean.IsSelfHosted() && clean.ActiveServer().Public() &&
                 clean.GetDefaultServerHost() == "api.crossdesk.cn" &&
                 clean.GetDefaultSignalServerPort() == 9099 &&
                 clean.GetSignalServerHost().empty() && clean.SavedServers().empty());
#ifdef _WIN32
    const auto route = clean.GetUpdateProxy();
    const auto system = crossdesk::FixedSystemProxy();
    ok &= Expect("updates follow the Windows fixed proxy when launched outside a shell",
                 route.valid && route.url == system.value_or("") && route.username.empty() &&
                 route.password.empty() && route.automatic);
    ok &= Expect("automatic update routing never enables a remote session proxy",
                 clean.GetProxySettings().mode == crossdesk::ProxyMode::Off &&
                 clean.GetSignalingProxy().empty());
    if (argc == 2) {
      const std::string mode = argv[1];
      auto live = route;
      if (mode == "--live-no-proxy") live.url.clear();
      ok &= (mode == "--live-update" || mode == "--live-no-proxy") && LiveUpdate(live, test_dir);
    }
    _putenv_s("HTTPS_PROXY", "http://127.0.0.1:18088");
    ok &= Expect("the download environment has priority over the Windows default",
                 clean.GetUpdateProxy().url.empty() && !clean.GetUpdateProxy().automatic);
    _putenv_s("HTTPS_PROXY", "");
#endif
  }
  {
    std::ofstream out(file);
    out << "[Settings]\nenable_self_hosted=true\nsignal_server_host=example.org\n"
           "signal_server_port=9909\nboss_key_first=112\nboss_key_second=112\n";
    if (!out) throw std::runtime_error("Cannot create configuration fixture");
  }
  for (auto mode : {ConfigCenter::LoadMode::RepairFile, ConfigCenter::LoadMode::ReadOnly}) {
    ConfigCenter existing(file, mode);
    ok &= Expect("migration and restart retain custom signaling and boss key",
                 existing.IsSelfHosted() && existing.ActiveServer().host == "example.org" &&
                 existing.ActiveServer().port == 9909 && existing.SavedServers().size() == 1 &&
                 existing.GetBossKey() == std::make_pair(112, 112) &&
                 std::string(crossdesk::kUpdateServerHost) == "api.github.com");
  }
#ifdef _WIN32
  {
    std::ofstream out(file);
    out << "[Settings]\nnetwork_proxy_mode=2\nnetwork_proxy_url=http://127.0.0.1:18089\n";
    if (!out) return 1;
  }
  {
    _putenv_s("HTTPS_PROXY", "http://127.0.0.1:18088");
    ConfigCenter manual(file, ConfigCenter::LoadMode::ReadOnly);
    const auto route = manual.GetUpdateProxy();
    ok &= Expect("an explicit application proxy wins over environment and system settings",
                 route.valid && route.url == "http://127.0.0.1:18089" && !route.automatic);
    _putenv_s("HTTPS_PROXY", "");
  }
#endif
  crossdesk::get_logger()->sinks().clear();
  fs::remove(logs / "latest.log");
  fs::remove(logs / "crossdesk.log");
  fs::remove(logs);
  fs::remove(file);
  fs::remove(test_dir);
  return ok ? 0 : 1;
}
