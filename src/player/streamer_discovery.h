#pragma once

#include <Arduino.h>

#include <vector>

// Finds network streamers over mDNS: WiiM (and other LinkPlay) streamers advertise _linkplay._tcp,
// Bluesound (BluOS) players _musc._tcp.
namespace streamers {

enum class Kind : uint8_t { kWiim, kBluesound };

struct Device {
  String name;  // mDNS hostname, e.g. "WiiM-Mini-1A2B" or "NODE2i-LIVINGROOM"
  String ip;
};

// Blocks for about two seconds. Needs Wi-Fi.
std::vector<Device> discover(Kind kind);

// Which streamer a source talks to, from its setting: empty (the first one found), a streamer's mDNS
// name with no dots (what the settings page's list saves, since routers hand out new addresses), or an
// address someone typed.
class Finder {
 public:
  Finder(Kind kind, const char* tag) : kind_(kind), tag_(tag) {}
  void configure(const String& setting);
  // Looks on the network: the streamer named in the setting, else the first one found. A typed address
  // that stopped answering is swapped for the streamer on the network only if there's exactly one (it
  // most likely got a new address), otherwise it's tried again. Empty if there's nothing to try.
  String find() const;
  // The address to use before looking: a typed one, or empty.
  const String& fixedHost() const { return fixed_host_; }

 private:
  Kind kind_;
  const char* tag_;    // for the log
  String name_;        // the streamer to find by name, or empty for the first one (when fixed_host_ is empty)
  String fixed_host_;  // an address typed into the settings
};

}  // namespace streamers
