#include "streamer_discovery.h"

#include <ESPmDNS.h>

namespace streamers {

std::vector<Device> discover(Kind kind) {
  std::vector<Device> found;
  int n = MDNS.queryService(kind == Kind::kWiim ? "linkplay" : "musc", "tcp");
  for (int i = 0; i < n; i++) found.push_back({MDNS.hostname(i), MDNS.IP(i).toString()});
  return found;
}

void Finder::configure(const String& setting) {
  name_ = "";
  fixed_host_ = "";
  if (setting.indexOf('.') < 0) name_ = setting;
  else fixed_host_ = setting;
}

String Finder::find() const {
  std::vector<Device> found = discover(kind_);
  const Device* pick = nullptr;
  for (const Device& d : found) {
    if (!name_.isEmpty() && d.name.equalsIgnoreCase(name_)) pick = &d;
  }
  if (name_.isEmpty() && !found.empty() && (fixed_host_.isEmpty() || found.size() == 1)) pick = &found[0];
  if (pick) {
    Serial.printf("%s: found %s at %s\n", tag_, pick->name.c_str(), pick->ip.c_str());
    return pick->ip;
  }
  if (fixed_host_.isEmpty()) {
    Serial.printf("%s: %s not found on the network\n", tag_, name_.isEmpty() ? "none" : name_.c_str());
  }
  return fixed_host_;
}

}  // namespace streamers
