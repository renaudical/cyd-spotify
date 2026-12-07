// Bluesound (BluOS) source: polls the player's HTTP API on port 11000 of the local network. Shows
// whatever that player plays, from any app (Spotify Connect, TIDAL, radio, AirPlay...).
#ifndef FAKE_PLAYER

#include <HTTPClient.h>
#include <WiFiClient.h>

#include "settings/settings.h"
#include "source.h"
#include "streamer_discovery.h"

namespace player {
namespace {

constexpr uint16_t kPort = 11000;
constexpr uint32_t kPollMs = 1000;
constexpr uint16_t kTimeoutMs = 3000;
// Failed polls in a row before looking for the player again (it may have a new address).
constexpr int kFailuresBeforeRediscover = 3;

// Appends code point cp to out as UTF-8.
void appendUtf8(String& out, uint32_t cp) {
  char buf[5] = {};
  if (cp < 0x80) {
    buf[0] = cp;
  } else if (cp < 0x800) {
    buf[0] = 0xC0 | cp >> 6;
    buf[1] = 0x80 | (cp & 0x3F);
  } else if (cp < 0x10000) {
    buf[0] = 0xE0 | cp >> 12;
    buf[1] = 0x80 | (cp >> 6 & 0x3F);
    buf[2] = 0x80 | (cp & 0x3F);
  } else {
    buf[0] = 0xF0 | cp >> 18;
    buf[1] = 0x80 | (cp >> 12 & 0x3F);
    buf[2] = 0x80 | (cp >> 6 & 0x3F);
    buf[3] = 0x80 | (cp & 0x3F);
  }
  out += buf;
}

// The text of the first <tag>…</tag> in xml, with XML entities decoded; empty if there's none.
String element(const String& xml, const char* tag) {
  String open = String('<') + tag + '>';
  int start = xml.indexOf(open);
  if (start < 0) return "";
  start += open.length();
  int end = xml.indexOf(String("</") + tag + '>', start);
  if (end < 0) return "";

  String out;
  out.reserve(end - start);
  for (int i = start; i < end; i++) {
    char c = xml[i];
    int semi = c == '&' ? xml.indexOf(';', i) : -1;
    if (semi < 0 || semi > end || semi - i > 10) {
      out += c;
      continue;
    }
    String entity = xml.substring(i + 1, semi);
    if (entity == "amp") out += '&';
    else if (entity == "lt") out += '<';
    else if (entity == "gt") out += '>';
    else if (entity == "quot") out += '"';
    else if (entity == "apos") out += '\'';
    else if (entity.startsWith("#x")) appendUtf8(out, strtoul(entity.c_str() + 2, nullptr, 16));
    else if (entity.startsWith("#")) appendUtf8(out, strtoul(entity.c_str() + 1, nullptr, 10));
    else out += xml.substring(i, semi + 1);
    i = semi;
  }
  return out;
}

// The value of attribute attr in the tag starting at xml[start], with &amp; decoded; empty if there's none.
String attribute(const String& xml, int start, const char* attr) {
  int end = xml.indexOf('>', start);
  String key = String(' ') + attr + "=\"";
  int at = xml.indexOf(key, start);
  if (at < 0 || at > end) return "";
  at += key.length();
  String value = xml.substring(at, xml.indexOf('"', at));
  value.replace("&amp;", "&");
  return value;
}

// Where skip or back goes. Services that keep their own queue (Spotify Connect, radio) list them in
// <actions>, and /Skip and /Back answer "skip disabled": the action's url if it has one, otherwise the
// service's own command (/Action?service=Spotify&action=Next, checked on a Node 2i). Otherwise the
// player's queue.
String transportPath(const String& xml, const char* action, const char* service_action, const char* fallback) {
  int tag = xml.indexOf(String("<action name=\"") + action + '"');
  if (tag < 0) return fallback;
  String url = attribute(xml, tag, "url");
  if (url.length()) return url;
  String service = element(xml, "service");
  if (service.isEmpty()) return fallback;
  return "/Action?service=" + service + "&action=" + service_action;
}

class BluesoundSource : public Source {
 public:
  const char* name() const override { return "Bluesound"; }

  Result poll(Poll& out) override {
    if (!started_) start();
    if (host_.isEmpty() && !findHost()) return Result::kNotFound;

    String reply;
    if (!request("/Status", reply)) return failed();
    if (reply.indexOf("<status") < 0) {
      Serial.println("bluesound: bad /Status reply");
      return failed();
    }
    failures_ = 0;
    out.status = parseStatus(element(reply, "state"));
    // title1–3 are the three lines BluOS apps show (for radio: the station, then the song); name,
    // artist and album are there for tracks only.
    String title = element(reply, "title1"), artist = element(reply, "title2"), album = element(reply, "title3");
    if (title.isEmpty()) title = element(reply, "name");
    if (artist.isEmpty()) artist = element(reply, "artist");
    if (album.isEmpty()) album = element(reply, "album");
    copyText(out.title, sizeof(out.title), title.c_str());
    copyText(out.artist, sizeof(out.artist), artist.c_str());
    copyText(out.album, sizeof(out.album), album.c_str());
    out.position_ms = element(reply, "secs").toInt() * 1000;
    out.duration_ms = element(reply, "totlen").toInt() * 1000;
    out.polled_at_ms = millis();

    skip_path_ = transportPath(reply, "skip", "Next", "/Skip");
    back_path_ = transportPath(reply, "back", "Previous", "/Back");

    // An absolute URL (e.g. Spotify's CDN) or a path on the player, like /Artwork?service=….
    art_url_ = element(reply, "image");
    if (art_url_.startsWith("/")) art_url_ = base() + art_url_;
    else if (!art_url_.startsWith("http")) art_url_ = "";
    return Result::kOk;
  }

  String artUrl() override { return art_url_; }

  void send(Command command, const Poll& last) override {
    String path = command == Command::kNext       ? skip_path_
                  : command == Command::kPrevious ? back_path_
                  : last.status == Status::kPlaying ? "/Pause"
                                                    : "/Play";
    String reply;
    if (request(path.c_str(), reply) && reply.indexOf("<error") >= 0) {
      Serial.printf("bluesound: %s refused: %s\n", path.c_str(), reply.c_str());
    }
  }

  void disconnect() override {
    http_.end();
    tcp_.stop();
  }

  uint32_t pollIntervalMs(Status) const override { return kPollMs; }

 private:
  void start() {
    started_ = true;
    finder_.configure(settings::bluesoundHost());
    host_ = finder_.fixedHost();
    http_.setReuse(true);
    http_.setConnectTimeout(kTimeoutMs);
    http_.setTimeout(kTimeoutMs);
  }

  String base() const { return "http://" + host_ + ':' + kPort; }

  bool request(const char* path, String& reply) {
    if (!http_.begin(tcp_, base() + path)) return false;
    int code = http_.GET();
    if (code != HTTP_CODE_OK) {
      Serial.printf("bluesound: %s failed (%d %s)\n", path, code, http_.errorToString(code).c_str());
      http_.end();
      return false;
    }
    reply = http_.getString();
    http_.end();  // keeps the connection open for the next request (setReuse)
    return true;
  }

  Result failed() {
    if (++failures_ >= kFailuresBeforeRediscover) host_ = "";
    return Result::kFailed;
  }

  static Status parseStatus(const String& s) {
    // "stream" is a radio or other endless stream playing; "connecting" is buffering.
    if (s == "play" || s == "stream" || s == "connecting") return Status::kPlaying;
    if (s == "pause") return Status::kPaused;
    return Status::kStopped;
  }

  // False if there's nothing to try.
  bool findHost() {
    failures_ = 0;
    disconnect();  // any open connection is to the old address
    host_ = finder_.find();
    return !host_.isEmpty();
  }

  bool started_ = false;
  String host_;  // the address in use; empty until found
  streamers::Finder finder_{streamers::Kind::kBluesound, "bluesound"};
  int failures_ = 0;
  String art_url_;
  String skip_path_ = "/Skip";
  String back_path_ = "/Back";
  WiFiClient tcp_;
  HTTPClient http_;
};

}  // namespace

Source* bluesoundSource() {
  static BluesoundSource source;
  return &source;
}

}  // namespace player

#endif  // FAKE_PLAYER
