#ifndef CROSSDESK_UPDATER_DOWNLOAD_ROUTES_H
#define CROSSDESK_UPDATER_DOWNLOAD_ROUTES_H

#include "updater/update_core.h"

#include <algorithm>
#include <deque>

namespace crossdesk::updater {
enum class Source { Configured, Direct, Mirror };

inline std::deque<Source> DownloadRoutes(const Artifact& package, const HttpProxyRoute& proxy) {
  if (!proxy.automatic || package.platform != "windows-x64") return {Source::Configured};
  std::deque<Source> routes;
  if (!proxy.url.empty()) routes.push_back(Source::Configured);
  routes.push_back(Source::Direct);
  if (!package.mirror.empty()) routes.push_back(Source::Mirror);
  return routes;
}

inline void ChooseSource(std::deque<Source>& routes, Source source) {
  const auto it = std::find(routes.begin(), routes.end(), source);
  if (it != routes.end()) std::rotate(routes.begin(), it, it + 1);
}

inline bool NextSource(std::deque<Source>& routes) {
  if (routes.size() <= 1) return false;
  routes.pop_front();
  return true;
}
}  // namespace crossdesk::updater
#endif
