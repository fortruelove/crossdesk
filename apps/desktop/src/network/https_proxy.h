/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-09
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _HTTPS_PROXY_H_
#define _HTTPS_PROXY_H_

#include <cstdlib>
#include <string>

namespace crossdesk {
struct HttpProxyRoute {
  std::string url, username, password;
  bool valid = true;
  // Only the Windows default may try alternatives to the configured route.
  bool automatic = false;
};

inline bool HasHttpsProxy() {
  const auto* lower = std::getenv("https_proxy");
  const auto* upper = std::getenv("HTTPS_PROXY");
  return (lower && *lower) || (upper && *upper);
}
}  // namespace crossdesk
#endif
