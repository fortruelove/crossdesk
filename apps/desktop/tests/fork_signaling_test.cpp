#include "config_center.h"
#include "rd_log.h"
#include "updater/update_core.h"
#include "version_checker.h"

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

int main() {
  using crossdesk::ConfigCenter;
  namespace fs = std::filesystem;
  const auto test_dir = fs::temp_directory_path() / ("crossdesk-routing-" + crossdesk::updater::RandomId());
  if (!fs::create_directory(test_dir)) return 1;
  const auto file = test_dir / "config.ini";
  bool ok = true;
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
  crossdesk::get_logger()->sinks().clear();
  fs::remove(logs / "latest.log");
  fs::remove(logs / "crossdesk.log");
  fs::remove(logs);
  fs::remove(file);
  fs::remove(test_dir);
  return ok ? 0 : 1;
}
