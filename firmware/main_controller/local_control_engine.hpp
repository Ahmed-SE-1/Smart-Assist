#pragma once

#include <ArduinoJson.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace smartassist {

inline bool constantTimeEqualsBytes(const uint8_t* left, const uint8_t* right, size_t len) {
  uint8_t diff = 0;
  for (size_t i = 0; i < len; ++i) {
    diff |= left[i] ^ right[i];
  }
  return diff == 0;
}

inline bool constantTimeEqualsStr(const std::string& left, const std::string& right) {
  if (left.size() != right.size()) return false;
  return constantTimeEqualsBytes(
      reinterpret_cast<const uint8_t*>(left.data()),
      reinterpret_cast<const uint8_t*>(right.data()),
      left.size());
}

inline std::string hexEncode(const uint8_t* data, size_t len) {
  static const char hex[] = "0123456789abcdef";
  std::string out;
  out.resize(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = hex[(data[i] >> 4) & 0x0f];
    out[i * 2 + 1] = hex[data[i] & 0x0f];
  }
  return out;
}

inline std::string base64UrlEncode(const uint8_t* data, size_t len) {
  static const char table[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < len; ++i) {
    acc = (acc << 8) | data[i];
    bits += 8;
    while (bits >= 6) {
      bits -= 6;
      out.push_back(table[(acc >> bits) & 0x3f]);
    }
  }
  if (bits > 0) {
    out.push_back(table[(acc << (6 - bits)) & 0x3f]);
  }
  return out;
}

inline int base64UrlCharValue(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '-') return 62;
  if (c == '_') return 63;
  return -1;
}

inline bool base64UrlDecode(const std::string& input, std::vector<uint8_t>& out) {
  out.clear();
  if (input.empty() || (input.size() % 4) == 1) return false;
  out.reserve((input.size() * 3) / 4);
  uint32_t acc = 0;
  int bits = 0;
  for (char c : input) {
    const int val = base64UrlCharValue(c);
    if (val < 0) {
      out.clear();
      return false;
    }
    acc = (acc << 6) | static_cast<uint32_t>(val);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((acc >> bits) & 0xff));
    }
  }
  if (bits > 0 && ((acc & ((1U << bits) - 1U)) != 0)) {
    out.clear();
    return false;
  }
  return true;
}

inline bool hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg,
                       size_t msgLen, uint8_t out[32]) {
  const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (info == nullptr || key == nullptr || msg == nullptr) return false;
  return mbedtls_md_hmac(info, key, keyLen, msg, msgLen, out) == 0;
}

inline bool aesGcmEncrypt(const uint8_t key[32], const uint8_t iv[12],
                          const uint8_t* aad, size_t aadLen, const uint8_t* pt,
                          size_t ptLen, std::vector<uint8_t>& ct,
                          uint8_t tag[16]) {
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  bool ok = false;
  if (mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) == 0) {
    ct.resize(ptLen);
    ok = mbedtls_gcm_crypt_and_tag(
             &ctx, MBEDTLS_GCM_ENCRYPT, ptLen, iv, 12, aad, aadLen, pt,
             ptLen > 0 ? ct.data() : nullptr, 16, tag) == 0;
  }
  mbedtls_gcm_free(&ctx);
  if (!ok) ct.clear();
  return ok;
}

inline bool aesGcmDecrypt(const uint8_t key[32], const uint8_t iv[12],
                          const uint8_t* aad, size_t aadLen, const uint8_t* ct,
                          size_t ctLen, const uint8_t tag[16],
                          std::vector<uint8_t>& pt) {
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  bool ok = false;
  if (mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) == 0) {
    pt.resize(ctLen);
    ok = mbedtls_gcm_auth_decrypt(
             &ctx, ctLen, iv, 12, aad, aadLen, tag, 16, ct,
             ctLen > 0 ? pt.data() : nullptr) == 0;
  }
  mbedtls_gcm_free(&ctx);
  if (!ok) pt.clear();
  return ok;
}

inline bool isSafeIdentifier(const std::string& val, size_t minLen, size_t maxLen) {
  if (val.size() < minLen || val.size() > maxLen) return false;
  for (char c : val) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

inline bool isSupportedNodeId(const std::string& nodeId) {
  return nodeId == "ROOM1_NODE" || nodeId == "ROOM2_NODE";
}

inline bool isAllowedNodeInCsv(const std::string& role, const std::string& csv,
                               const std::string& nodeId) {
  if (role == "owner" && csv == "*") return true;
  if (csv.empty() || !isSupportedNodeId(nodeId)) return false;
  size_t start = 0;
  while (start <= csv.size()) {
    const size_t comma = csv.find(',', start);
    const std::string token = (comma == std::string::npos)
                                  ? csv.substr(start)
                                  : csv.substr(start, comma - start);
    if (token == nodeId) return true;
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return false;
}

struct LocalGrant {
  std::string grantId;
  std::string uid;
  std::string houseId;
  std::string controllerId;
  std::string role;
  std::string allowedNodesCsv;
  int localGeneration = 0;
  int64_t issuedAt = 0;
  int64_t expiresAt = 0;
};

inline bool deriveUserGrantKey(const uint8_t controllerKey[32],
                               const LocalGrant& grant,
                               uint8_t outKey[32]) {
  if (grant.grantId.find('|') != std::string::npos ||
      grant.uid.find('|') != std::string::npos ||
      grant.houseId.find('|') != std::string::npos ||
      grant.controllerId.find('|') != std::string::npos ||
      grant.role.find('|') != std::string::npos ||
      grant.allowedNodesCsv.find('|') != std::string::npos) {
    return false;
  }
  std::string canonical = "smartassist-local-grant-v1|";
  canonical += grant.grantId + "|" + grant.uid + "|" + grant.houseId + "|";
  canonical += grant.controllerId + "|" + grant.role + "|" + grant.allowedNodesCsv + "|";
  canonical += std::to_string(grant.localGeneration) + "|";
  canonical += std::to_string(grant.issuedAt) + "|";
  canonical += std::to_string(grant.expiresAt);
  return hmacSha256(controllerKey, 32,
                    reinterpret_cast<const uint8_t*>(canonical.data()),
                    canonical.size(), outKey);
}

struct ChallengeSlot {
  std::string challenge;
  uint32_t expiresAtMs = 0;
  bool used = true;
};

class ChallengeManager {
 public:
  static constexpr size_t kMaxSlots = 8;
  static constexpr uint32_t kChallengeTtlMs = 30000;

  std::string issue(uint32_t nowMs,
                    const std::function<void(uint8_t*, size_t)>& rng) {
    uint8_t raw[24] = {};
    rng(raw, sizeof(raw));
    const std::string challenge = hexEncode(raw, sizeof(raw));
    std::memset(raw, 0, sizeof(raw));

    size_t target = 0;
    for (size_t i = 0; i < kMaxSlots; ++i) {
      if (slots_[i].challenge.empty() || slots_[i].used ||
          static_cast<int32_t>(slots_[i].expiresAtMs - nowMs) <= 0) {
        target = i;
        break;
      }
      if (static_cast<int32_t>(slots_[i].expiresAtMs - slots_[target].expiresAtMs) < 0) {
        target = i;
      }
    }
    slots_[target].challenge = challenge;
    slots_[target].expiresAtMs = nowMs + kChallengeTtlMs;
    slots_[target].used = false;
    return challenge;
  }

  bool consume(const std::string& challenge, uint32_t nowMs) {
    if (challenge.size() != 48) return false;
    bool matched = false;
    for (auto& slot : slots_) {
      if (slot.challenge.size() == 48 &&
          constantTimeEqualsStr(slot.challenge, challenge)) {
        const bool alive =
            !slot.used && static_cast<int32_t>(slot.expiresAtMs - nowMs) > 0;
        slot.used = true;
        slot.challenge.clear();
        if (alive) matched = true;
      }
    }
    return matched;
  }

  void clear() {
    for (auto& slot : slots_) {
      slot.challenge.clear();
      slot.used = true;
      slot.expiresAtMs = 0;
    }
  }

 private:
  std::array<ChallengeSlot, kMaxSlots> slots_{};
};

enum class CommandStatus {
  kNone,
  kForwarding,
  kForwardedUnconfirmed,
  kExecuted,
  kDuplicate,
  kFailed,
  kTimeout,
};

inline const char* commandStatusName(CommandStatus s) {
  switch (s) {
    case CommandStatus::kForwarding:
      return "accepted";
    case CommandStatus::kForwardedUnconfirmed:
      return "forwarded_unconfirmed";
    case CommandStatus::kExecuted:
      return "executed";
    case CommandStatus::kDuplicate:
      return "duplicate";
    case CommandStatus::kFailed:
      return "failed";
    case CommandStatus::kTimeout:
      return "unknown";
    case CommandStatus::kNone:
    default:
      return "unknown";
  }
}

struct RecentCommandEntry {
  std::string commandId;
  std::string nodeId;
  int channel = -1;
  std::string requestedState;
  std::string confirmedState;
  CommandStatus status = CommandStatus::kNone;
  std::string errorCode;
  std::string source;
};

/// A command that reached a reportable outcome (Node ack, delivery failure, or
/// acknowledgement timeout). Drained by the firmware loop and reported to the
/// Worker for remote commands, or as a state report for local commands.
struct FinalizedCommand {
  std::string commandId;
  std::string nodeId;
  int channel = -1;
  std::string requestedState;
  std::string confirmedState;
  CommandStatus status = CommandStatus::kNone;
  std::string errorCode;
  std::string source;
};

/// Worker lifecycle name for a finalized firmware status.
inline const char* workerStatusName(CommandStatus s) {
  switch (s) {
    case CommandStatus::kExecuted:
      return "executed";
    case CommandStatus::kFailed:
      return "failed";
    case CommandStatus::kForwarding:
      return "accepted";
    case CommandStatus::kForwardedUnconfirmed:
    case CommandStatus::kTimeout:
    default:
      return "timeout";
  }
}

/// ESP-NOW frame prefixes. Commands to Nodes stay the original bare JSON.
constexpr char kNodeAckPrefix[] = "ACK:";
constexpr char kNodePirPrefix[] = "PIR_EVENT:";

struct PendingCommand {
  bool active = false;
  std::string commandId;
  std::string nodeId;
  int channel = -1;
  std::string requestedState;
  uint32_t startedAtMs = 0;
  bool txDone = false;
  bool txOk = false;
  bool nodeAcked = false;
  bool nodeOk = false;
  std::string confirmedState;
  std::string source;
};

struct CommandDispatchOutcome {
  CommandStatus status = CommandStatus::kFailed;
  std::string commandId;
  std::string nodeId;
  int channel = -1;
  std::string requestedState;
  std::string confirmedState;
  bool espNowSent = false;
  bool nodeAcked = false;
  bool isDuplicate = false;
  std::string errorCode;
};

class CommandEngine {
 public:
  static constexpr size_t kRecentSize = 32;
  static constexpr size_t kPendingSize = 4;
  static constexpr uint32_t kAckTimeoutMs = 1500;

  using EspNowSendFn =
      std::function<bool(const std::string& nodeId, const uint8_t* data, size_t len)>;
  using NodeEventPublishFn =
      std::function<void(const std::string& nodeId, const std::string& jsonPayload)>;

  CommandDispatchOutcome submit(const std::string& source,
                                const std::string& nodeId,
                                const std::string& commandId,
                                int channel,
                                const std::string& state,
                                uint32_t nowMs,
                                const EspNowSendFn& espNowSend) {
    CommandDispatchOutcome result;
    result.commandId = commandId;
    result.nodeId = nodeId;
    result.channel = channel;
    result.requestedState = state;

    if (!isSupportedNodeId(nodeId) || !isSafeIdentifier(commandId, 32, 64) ||
        channel < 0 || channel > 2 || (state != "ON" && state != "OFF")) {
      result.status = CommandStatus::kFailed;
      result.errorCode = "invalid-argument";
      return result;
    }

    for (const auto& entry : recent_) {
      if (entry.commandId == commandId) {
        result.status = CommandStatus::kDuplicate;
        result.isDuplicate = true;
        result.confirmedState = entry.confirmedState;
        result.espNowSent = (entry.status == CommandStatus::kForwarding ||
                             entry.status == CommandStatus::kForwardedUnconfirmed ||
                             entry.status == CommandStatus::kExecuted);
        result.nodeAcked = (entry.status == CommandStatus::kExecuted);
        result.errorCode = entry.errorCode;
        return result;
      }
    }

    JsonDocument compact;
    compact["cmdId"] = commandId.c_str();
    compact["channel"] = channel;
    compact["state"] = state.c_str();
    char encoded[192] = {};
    const size_t encodedLen = serializeJson(compact, encoded, sizeof(encoded));
    if (encodedLen == 0 || encodedLen >= sizeof(encoded) || encodedLen > 250) {
      result.status = CommandStatus::kFailed;
      result.errorCode = "payload-too-large";
      return result;
    }

    const size_t slot = recentCursor_++ % kRecentSize;
    recent_[slot] = RecentCommandEntry{
        commandId, nodeId, channel, state, "", CommandStatus::kForwarding, "", source};

    if (!espNowSend(nodeId, reinterpret_cast<const uint8_t*>(encoded), encodedLen)) {
      recent_[slot] = RecentCommandEntry{};
      result.status = CommandStatus::kFailed;
      result.errorCode = "espnow-send-failed";
      return result;
    }

    size_t pendingIdx = kPendingSize;
    for (size_t i = 0; i < kPendingSize; ++i) {
      if (!pending_[i].active) {
        pendingIdx = i;
        break;
      }
    }
    if (pendingIdx == kPendingSize) {
      pendingIdx = 0;
      for (size_t i = 1; i < kPendingSize; ++i) {
        if (static_cast<int32_t>(pending_[i].startedAtMs -
                                 pending_[pendingIdx].startedAtMs) < 0) {
          pendingIdx = i;
        }
      }
    }
    pending_[pendingIdx] = PendingCommand{
        true, commandId, nodeId, channel, state, nowMs,
        false, false, false, false, "", source};

    result.status = CommandStatus::kForwarding;
    result.espNowSent = true;
    return result;
  }

  void onEspNowTxResult(const std::string& nodeId, bool success, uint32_t nowMs) {
    (void)nowMs;
    PendingCommand* target = nullptr;
    for (auto& p : pending_) {
      if (p.active && p.nodeId == nodeId && !p.txDone) {
        if (target == nullptr ||
            static_cast<int32_t>(p.startedAtMs - target->startedAtMs) < 0) {
          target = &p;
        }
      }
    }
    if (target == nullptr) return;
    target->txDone = true;
    target->txOk = success;
    if (!success) {
      updateRecentStatus(target->commandId, CommandStatus::kFailed, "",
                         "node-unreachable");
      finalize(*target, CommandStatus::kFailed, "", "node-unreachable");
      target->active = false;
    }
  }

  bool onNodeAckJson(const std::string& nodeId,
                     const char* payload,
                     size_t len,
                     uint32_t nowMs,
                     const NodeEventPublishFn& publishEvent) {
    (void)nowMs;
    if (!isSupportedNodeId(nodeId) || payload == nullptr || len == 0 || len > 250) {
      return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, payload, len) || !doc.is<JsonObject>()) {
      return false;
    }
    if (!doc["cmdId"].is<const char*>() || !doc["channel"].is<int>() ||
        !doc["state"].is<const char*>()) {
      return false;
    }
    const std::string cmdId = doc["cmdId"].as<const char*>();
    const int channel = doc["channel"].as<int>();
    const std::string state = doc["state"].as<const char*>();
    const bool ok = doc["ok"].is<bool>() ? doc["ok"].as<bool>() : true;
    if (!isSafeIdentifier(cmdId, 32, 64) || channel < 0 || channel > 2 ||
        (state != "ON" && state != "OFF")) {
      return false;
    }

    // The acknowledgement must correlate to a command this controller sent to
    // exactly this Node and channel. A state that contradicts the request is a
    // failure, never an execution.
    const RecentCommandEntry* recent = nullptr;
    for (const auto& r : recent_) {
      if (r.commandId == cmdId && r.nodeId == nodeId) {
        recent = &r;
        break;
      }
    }
    if (recent == nullptr || recent->channel != channel) return false;
    if (recent->status == CommandStatus::kExecuted ||
        recent->status == CommandStatus::kFailed) {
      return true;  // duplicate acknowledgement; outcome already recorded
    }
    const bool stateMatches = (recent->requestedState == state);
    const bool executed = ok && stateMatches;
    const char* errorCode = executed ? "" : (!ok ? "node-rejected" : "state-mismatch");

    PendingCommand* matched = nullptr;
    for (auto& p : pending_) {
      if (p.active && p.commandId == cmdId && p.nodeId == nodeId) {
        p.txDone = true;
        p.txOk = true;
        p.nodeAcked = true;
        p.nodeOk = executed;
        p.confirmedState = state;
        p.active = false;
        matched = &p;
        break;
      }
    }
    const CommandStatus finalStatus = executed ? CommandStatus::kExecuted : CommandStatus::kFailed;
    if (matched != nullptr) {
      finalize(*matched, finalStatus, state, errorCode);
    } else {
      // Late acknowledgement after the timeout was already reported.
      PendingCommand late{true, cmdId, nodeId, channel, recent->requestedState, nowMs,
                          true, true, true, executed, state, recent->source};
      finalize(late, finalStatus, state, errorCode);
    }
    updateRecentStatus(cmdId, finalStatus, state, errorCode);

    if (publishEvent) {
      JsonDocument event;
      event["event"] = "relay_state";
      event["cmdId"] = cmdId.c_str();
      event["nodeId"] = nodeId.c_str();
      event["channel"] = channel;
      event["device"] = (channel == 1 ? "fan" : (channel == 2 ? "light" : "all"));
      event["state"] = state.c_str();
      event["ok"] = executed;
      std::string out;
      serializeJson(event, out);
      publishEvent(nodeId, out);
    }
    return true;
  }

  void pollTimeouts(uint32_t nowMs) {
    for (auto& p : pending_) {
      if (!p.active) continue;
      if (static_cast<uint32_t>(nowMs - p.startedAtMs) >= kAckTimeoutMs) {
        if (p.txDone && p.txOk) {
          // Delivered at the radio layer but never confirmed by the Node.
          updateRecentStatus(p.commandId, CommandStatus::kForwardedUnconfirmed, "",
                             "node-ack-timeout");
          finalize(p, CommandStatus::kForwardedUnconfirmed, "", "node-ack-timeout");
        } else if (p.txDone && !p.txOk) {
          updateRecentStatus(p.commandId, CommandStatus::kFailed, "",
                             "node-unreachable");
          finalize(p, CommandStatus::kFailed, "", "node-unreachable");
        } else {
          updateRecentStatus(p.commandId, CommandStatus::kTimeout, "",
                             "espnow-tx-timeout");
          finalize(p, CommandStatus::kTimeout, "", "espnow-tx-timeout");
        }
        p.active = false;
      }
    }
  }

  CommandDispatchOutcome statusOf(const std::string& commandId) const {
    CommandDispatchOutcome out;
    out.commandId = commandId;
    for (const auto& p : pending_) {
      if (p.active && p.commandId == commandId) {
        out.nodeId = p.nodeId;
        out.channel = p.channel;
        out.requestedState = p.requestedState;
        out.espNowSent = !p.txDone || p.txOk;
        out.nodeAcked = p.nodeAcked;
        out.confirmedState = p.confirmedState;
        out.status = p.nodeAcked
                         ? (p.nodeOk ? CommandStatus::kExecuted
                                     : CommandStatus::kFailed)
                         : ((p.txDone && !p.txOk)
                                ? CommandStatus::kFailed
                                : (p.txDone ? CommandStatus::kForwardedUnconfirmed
                                            : CommandStatus::kForwarding));
        if (p.txDone && !p.txOk) out.errorCode = "node-unreachable";
        return out;
      }
    }
    for (const auto& r : recent_) {
      if (r.commandId == commandId) {
        out.nodeId = r.nodeId;
        out.channel = r.channel;
        out.requestedState = r.requestedState;
        out.confirmedState = r.confirmedState;
        out.status = r.status;
        out.espNowSent = (r.status == CommandStatus::kForwarding ||
                          r.status == CommandStatus::kForwardedUnconfirmed ||
                          r.status == CommandStatus::kExecuted);
        out.nodeAcked = (r.status == CommandStatus::kExecuted);
        out.errorCode = r.errorCode;
        return out;
      }
    }
    out.status = CommandStatus::kNone;
    return out;
  }

  void clear() {
    for (auto& r : recent_) r = RecentCommandEntry{};
    for (auto& p : pending_) p = PendingCommand{};
    recentCursor_ = 0;
    finalized_.clear();
  }

  bool hasActivePending() const {
    for (const auto& p : pending_) {
      if (p.active) return true;
    }
    return false;
  }

  /// Returns and clears outcomes ready to be reported (bounded).
  std::vector<FinalizedCommand> drainFinalized() {
    std::vector<FinalizedCommand> out;
    out.swap(finalized_);
    return out;
  }

  static constexpr size_t kMaxFinalized = 16;

 private:
  void finalize(const PendingCommand& p, CommandStatus status,
                const std::string& confirmedState, const std::string& errorCode) {
    if (finalized_.size() >= kMaxFinalized) {
      finalized_.erase(finalized_.begin());  // oldest dropped; Worker derives timeout
    }
    finalized_.push_back(FinalizedCommand{p.commandId, p.nodeId, p.channel,
                                          p.requestedState, confirmedState, status,
                                          errorCode, p.source});
  }

  std::vector<FinalizedCommand> finalized_;
  void updateRecentStatus(const std::string& commandId,
                          CommandStatus status,
                          const std::string& confirmedState,
                          const std::string& errorCode) {
    for (auto& r : recent_) {
      if (r.commandId == commandId) {
        r.status = status;
        if (!confirmedState.empty()) r.confirmedState = confirmedState;
        if (!errorCode.empty()) r.errorCode = errorCode;
        return;
      }
    }
  }

  std::array<RecentCommandEntry, kRecentSize> recent_{};
  size_t recentCursor_ = 0;
  std::array<PendingCommand, kPendingSize> pending_{};
};

struct ControllerLocalConfig {
  bool enabled = false;
  std::string houseId;
  std::string controllerId;
  int localGeneration = 0;
  int64_t minIssuedAt = 0;
  bool hasKey = false;
  uint8_t controllerKey[32] = {};
  bool wifiConnected = false;
  bool mqttConnected = false;
};

class LocalControlProtocolHandler {
 public:
  struct RequestContext {
    uint32_t nowMs = 0;
    int64_t effectiveUtcSeconds = 0;
    std::function<void(uint8_t*, size_t)> rng;
    CommandEngine::EspNowSendFn espNowSend;
    std::function<void()> pumpWait;
  };

  LocalControlProtocolHandler(ControllerLocalConfig& config,
                              CommandEngine& commandEngine)
      : config_(config), commands_(commandEngine) {}

  std::string handleFrame(const std::string& rawJson, RequestContext& ctx) {
    if (rawJson.empty() || rawJson.size() > 2048) {
      return plainError("invalid-argument", "Request frame size is invalid.");
    }
    JsonDocument req;
    if (deserializeJson(req, rawJson) || !req.is<JsonObject>() ||
        req["v"] != 1 || !req["op"].is<const char*>()) {
      return plainError("invalid-argument", "Malformed local request.");
    }
    if (!config_.enabled || !config_.hasKey || config_.houseId.empty() ||
        config_.controllerId.empty() || config_.localGeneration <= 0) {
      return plainError("failed-precondition", "Local controller access is not active.");
    }

    const std::string op = req["op"].as<const char*>();
    if (op == "challenge") {
      const std::string challenge = challenges_.issue(ctx.nowMs, ctx.rng);
      JsonDocument resp;
      resp["v"] = 1;
      resp["ok"] = true;
      resp["controllerId"] = config_.controllerId;
      resp["localGeneration"] = config_.localGeneration;
      resp["challenge"] = challenge;
      resp["expiresInSec"] = 30;
      resp["proto"] = "aes-256-gcm";
      std::string out;
      serializeJson(resp, out);
      return out;
    }

    if (op != "enc") {
      return plainError("invalid-argument", "Unsupported local operation.");
    }

    if (!req["challenge"].is<const char*>() ||
        !req["grant"].is<JsonObject>() ||
        !req["iv"].is<const char*>() ||
        !req["ct"].is<const char*>() ||
        !req["tag"].is<const char*>()) {
      return plainError("invalid-argument", "Missing encrypted request fields.");
    }

    const std::string challenge = req["challenge"].as<const char*>();
    // Consume the challenge immediately on the first verification attempt.
    if (!challenges_.consume(challenge, ctx.nowMs)) {
      return plainError("replay-detected", "Challenge is missing, expired, or already used.");
    }

    JsonObject grantObj = req["grant"].as<JsonObject>();
    LocalGrant grant;
    if (!grantObj["grantId"].is<const char*>() ||
        !grantObj["uid"].is<const char*>() ||
        !grantObj["houseId"].is<const char*>() ||
        !grantObj["controllerId"].is<const char*>() ||
        !grantObj["role"].is<const char*>() ||
        !grantObj["allowedNodes"].is<const char*>() ||
        !grantObj["localGeneration"].is<int>() ||
        !grantObj["issuedAt"].is<int64_t>() ||
        !grantObj["expiresAt"].is<int64_t>()) {
      return plainError("invalid-argument", "Grant claims are incomplete.");
    }
    grant.grantId = grantObj["grantId"].as<const char*>();
    grant.uid = grantObj["uid"].as<const char*>();
    grant.houseId = grantObj["houseId"].as<const char*>();
    grant.controllerId = grantObj["controllerId"].as<const char*>();
    grant.role = grantObj["role"].as<const char*>();
    grant.allowedNodesCsv = grantObj["allowedNodes"].as<const char*>();
    grant.localGeneration = grantObj["localGeneration"].as<int>();
    grant.issuedAt = grantObj["issuedAt"].as<int64_t>();
    grant.expiresAt = grantObj["expiresAt"].as<int64_t>();

    if (grant.houseId != config_.houseId ||
        grant.controllerId != config_.controllerId) {
      return plainError("permission-denied", "Grant does not match this controller or House.");
    }
    if (grant.localGeneration != config_.localGeneration) {
      return plainError("credential-rotated", "Local credentials were rotated; refresh access.");
    }
    if (grant.role != "owner" && grant.role != "member") {
      return plainError("permission-denied", "Unsupported role.");
    }
    if (ctx.effectiveUtcSeconds < 1700000000LL) {
      return plainError("clock-unavailable", "Controller clock is not synchronized.");
    }
    if (grant.issuedAt < config_.minIssuedAt ||
        grant.issuedAt > ctx.effectiveUtcSeconds + 300 ||
        ctx.effectiveUtcSeconds > grant.expiresAt) {
      return plainError("expired-credential", "Local access grant is expired or revoked.");
    }

    uint8_t userKey[32] = {};
    if (!deriveUserGrantKey(config_.controllerKey, grant, userKey)) {
      return plainError("unauthorized", "Could not derive local authorization key.");
    }

    std::vector<uint8_t> ivBytes;
    std::vector<uint8_t> ctBytes;
    std::vector<uint8_t> tagBytes;
    if (!base64UrlDecode(req["iv"].as<const char*>(), ivBytes) ||
        !base64UrlDecode(req["ct"].as<const char*>(), ctBytes) ||
        !base64UrlDecode(req["tag"].as<const char*>(), tagBytes) ||
        ivBytes.size() != 12 || tagBytes.size() != 16 || ctBytes.empty()) {
      std::memset(userKey, 0, sizeof(userKey));
      return plainError("invalid-argument", "Invalid encrypted frame encoding.");
    }

    std::string aad = "smartassist-local-msg-v1|" + challenge + "|" +
                      grant.grantId + "|" + grant.uid + "|" + grant.houseId + "|" +
                      grant.controllerId + "|" + grant.role + "|" +
                      grant.allowedNodesCsv + "|" +
                      std::to_string(grant.localGeneration) + "|" +
                      std::to_string(grant.issuedAt) + "|" +
                      std::to_string(grant.expiresAt);

    std::vector<uint8_t> ptBytes;
    const bool decrypted = aesGcmDecrypt(
        userKey, ivBytes.data(),
        reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
        ctBytes.data(), ctBytes.size(), tagBytes.data(), ptBytes);
    if (!decrypted) {
      std::memset(userKey, 0, sizeof(userKey));
      return plainError("unauthorized", "Local authentication tag verification failed.");
    }

    JsonDocument inner;
    const DeserializationError err = deserializeJson(
        inner, reinterpret_cast<const char*>(ptBytes.data()), ptBytes.size());
    std::memset(ptBytes.data(), 0, ptBytes.size());
    if (err || !inner.is<JsonObject>() || !inner["op"].is<const char*>() ||
        !inner["houseId"].is<const char*>() ||
        !inner["controllerId"].is<const char*>()) {
      const std::string out = encryptedError(userKey, challenge, ctx.rng,
                                             "invalid-argument", "Invalid command payload.");
      std::memset(userKey, 0, sizeof(userKey));
      return out;
    }

    if (std::string(inner["houseId"].as<const char*>()) != grant.houseId ||
        std::string(inner["controllerId"].as<const char*>()) != grant.controllerId) {
      const std::string out = encryptedError(userKey, challenge, ctx.rng,
                                             "permission-denied", "House or controller mismatch.");
      std::memset(userKey, 0, sizeof(userKey));
      return out;
    }

    const std::string innerOp = inner["op"].as<const char*>();
    if (innerOp == "status") {
      JsonDocument payload;
      payload["ok"] = true;
      payload["op"] = "status";
      payload["controllerId"] = config_.controllerId.c_str();
      payload["houseId"] = config_.houseId.c_str();
      payload["localGeneration"] = config_.localGeneration;
      payload["wifiConnected"] = config_.wifiConnected;
      payload["mqttConnected"] = config_.mqttConnected;
      const std::string out = encryptResponse(userKey, challenge, ctx.rng, payload);
      std::memset(userKey, 0, sizeof(userKey));
      return out;
    }

    if (innerOp == "cmd") {
      if (!inner["commandId"].is<const char*>() ||
          !inner["nodeId"].is<const char*>() ||
          !inner["channel"].is<int>() ||
          !inner["state"].is<const char*>()) {
        const std::string out = encryptedError(userKey, challenge, ctx.rng,
                                               "invalid-argument", "Command parameters missing.");
        std::memset(userKey, 0, sizeof(userKey));
        return out;
      }
      const std::string commandId = inner["commandId"].as<const char*>();
      const std::string nodeId = inner["nodeId"].as<const char*>();
      const int channel = inner["channel"].as<int>();
      const std::string state = inner["state"].as<const char*>();

      if (!isAllowedNodeInCsv(grant.role, grant.allowedNodesCsv, nodeId)) {
        const std::string out = encryptedError(
            userKey, challenge, ctx.rng, "permission-denied",
            "User is not authorized for this room node.");
        std::memset(userKey, 0, sizeof(userKey));
        return out;
      }

      CommandDispatchOutcome outcome = commands_.submit(
          "local", nodeId, commandId, channel, state, ctx.nowMs, ctx.espNowSend);
      if (outcome.status == CommandStatus::kForwarding && ctx.pumpWait) {
        ctx.pumpWait();
        outcome = commands_.statusOf(commandId);
      }

      JsonDocument payload;
      payload["ok"] = (outcome.status != CommandStatus::kFailed &&
                       outcome.status != CommandStatus::kTimeout &&
                       outcome.status != CommandStatus::kNone);
      payload["op"] = "cmd";
      payload["commandId"] = outcome.commandId.c_str();
      payload["status"] = outcome.isDuplicate ? "duplicate" : commandStatusName(outcome.status);
      payload["nodeId"] = outcome.nodeId.c_str();
      payload["channel"] = outcome.channel;
      payload["requestedState"] = outcome.requestedState.c_str();
      payload["espNowSent"] = outcome.espNowSent;
      payload["nodeAcked"] = outcome.nodeAcked;
      if (!outcome.confirmedState.empty()) {
        payload["confirmedState"] = outcome.confirmedState.c_str();
      }
      if (!outcome.errorCode.empty()) {
        payload["errorCode"] = outcome.errorCode.c_str();
      }
      const std::string out = encryptResponse(userKey, challenge, ctx.rng, payload);
      std::memset(userKey, 0, sizeof(userKey));
      return out;
    }

    const std::string out = encryptedError(userKey, challenge, ctx.rng,
                                           "invalid-argument", "Unknown inner operation.");
    std::memset(userKey, 0, sizeof(userKey));
    return out;
  }

  void resetChallenges() { challenges_.clear(); }

 private:
  static std::string plainError(const char* code, const char* message) {
    JsonDocument doc;
    doc["v"] = 1;
    doc["ok"] = false;
    JsonObject err = doc["error"].to<JsonObject>();
    err["code"] = code;
    err["message"] = message;
    std::string out;
    serializeJson(doc, out);
    return out;
  }

  static std::string encryptedError(
      const uint8_t userKey[32],
      const std::string& challenge,
      const std::function<void(uint8_t*, size_t)>& rng,
      const char* code,
      const char* message) {
    JsonDocument payload;
    payload["ok"] = false;
    JsonObject err = payload["error"].to<JsonObject>();
    err["code"] = code;
    err["message"] = message;
    return encryptResponse(userKey, challenge, rng, payload);
  }

  static std::string encryptResponse(
      const uint8_t userKey[32],
      const std::string& challenge,
      const std::function<void(uint8_t*, size_t)>& rng,
      const JsonDocument& payload) {
    std::string pt;
    serializeJson(payload, pt);
    uint8_t iv[12] = {};
    rng(iv, sizeof(iv));
    const std::string aad = "smartassist-local-resp-v1|" + challenge;
    std::vector<uint8_t> ct;
    uint8_t tag[16] = {};
    if (!aesGcmEncrypt(userKey, iv,
                       reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
                       reinterpret_cast<const uint8_t*>(pt.data()), pt.size(),
                       ct, tag)) {
      return plainError("internal", "Response encryption failed.");
    }
    JsonDocument envelope;
    envelope["v"] = 1;
    envelope["ok"] = true;
    envelope["iv"] = base64UrlEncode(iv, sizeof(iv));
    envelope["ct"] = base64UrlEncode(ct.data(), ct.size());
    envelope["tag"] = base64UrlEncode(tag, sizeof(tag));
    std::string out;
    serializeJson(envelope, out);
    return out;
  }

  ControllerLocalConfig& config_;
  CommandEngine& commands_;
  ChallengeManager challenges_;
};

}  // namespace smartassist
