#include "local_control_engine.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace smartassist;

namespace {

void deterministicRng(uint8_t* buf, size_t len) {
  static uint8_t counter = 1;
  for (size_t i = 0; i < len; ++i) {
    buf[i] = static_cast<uint8_t>((counter++ * 37U + i * 13U) & 0xffU);
  }
}

std::string buildEncryptedEnvelope(const uint8_t userKey[32],
                                   const std::string& challenge,
                                   const LocalGrant& grant,
                                   const std::string& plaintextJson) {
  uint8_t iv[12] = {};
  deterministicRng(iv, sizeof(iv));
  std::string aad = "smartassist-local-msg-v1|" + challenge + "|" +
                    grant.grantId + "|" + grant.uid + "|" + grant.houseId + "|" +
                    grant.controllerId + "|" + grant.role + "|" +
                    grant.allowedNodesCsv + "|" +
                    std::to_string(grant.localGeneration) + "|" +
                    std::to_string(grant.issuedAt) + "|" +
                    std::to_string(grant.expiresAt);
  std::vector<uint8_t> ct;
  uint8_t tag[16] = {};
  assert(aesGcmEncrypt(userKey, iv,
                       reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
                       reinterpret_cast<const uint8_t*>(plaintextJson.data()),
                       plaintextJson.size(), ct, tag));

  JsonDocument doc;
  doc["v"] = 1;
  doc["op"] = "enc";
  doc["challenge"] = challenge.c_str();
  JsonObject g = doc["grant"].to<JsonObject>();
  g["grantId"] = grant.grantId.c_str();
  g["uid"] = grant.uid.c_str();
  g["houseId"] = grant.houseId.c_str();
  g["controllerId"] = grant.controllerId.c_str();
  g["role"] = grant.role.c_str();
  g["allowedNodes"] = grant.allowedNodesCsv.c_str();
  g["localGeneration"] = grant.localGeneration;
  g["issuedAt"] = grant.issuedAt;
  g["expiresAt"] = grant.expiresAt;
  doc["iv"] = base64UrlEncode(iv, sizeof(iv));
  doc["ct"] = base64UrlEncode(ct.data(), ct.size());
  doc["tag"] = base64UrlEncode(tag, sizeof(tag));
  std::string out;
  serializeJson(doc, out);
  return out;
}

JsonDocument decryptResponse(const uint8_t userKey[32],
                             const std::string& challenge,
                             const std::string& rawResp) {
  JsonDocument env;
  assert(!deserializeJson(env, rawResp));
  assert(env["v"] == 1);
  assert(env["ok"] == true);
  std::vector<uint8_t> iv, ct, tag;
  assert(base64UrlDecode(env["iv"].as<const char*>(), iv));
  assert(base64UrlDecode(env["ct"].as<const char*>(), ct));
  assert(base64UrlDecode(env["tag"].as<const char*>(), tag));
  std::string aad = "smartassist-local-resp-v1|" + challenge;
  std::vector<uint8_t> pt;
  assert(aesGcmDecrypt(userKey, iv.data(),
                       reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
                       ct.data(), ct.size(), tag.data(), pt));
  JsonDocument inner;
  assert(!deserializeJson(inner, reinterpret_cast<const char*>(pt.data()), pt.size()));
  return inner;
}

std::string requestChallenge(LocalControlProtocolHandler& handler,
                             LocalControlProtocolHandler::RequestContext& ctx) {
  const std::string resp = handler.handleFrame("{\"v\":1,\"op\":\"challenge\"}", ctx);
  JsonDocument doc;
  assert(!deserializeJson(doc, resp));
  assert(doc["ok"] == true);
  assert(doc["houseId"].isNull());  // Must not leak houseId unauthenticated.
  return doc["challenge"].as<const char*>();
}

void testAuthenticationAndAuthorization() {
  ControllerLocalConfig cfg;
  cfg.enabled = true;
  cfg.houseId = "house_1";
  cfg.controllerId = "CTRL_abcdef123456";
  cfg.localGeneration = 1;
  cfg.minIssuedAt = 1796000000LL;
  cfg.hasKey = true;
  std::memset(cfg.controllerKey, 0x42, sizeof(cfg.controllerKey));
  cfg.wifiConnected = true;

  CommandEngine engine;
  LocalControlProtocolHandler handler(cfg, engine);

  struct SentPacket { std::string nodeId; std::string payload; };
  std::vector<SentPacket> sent;

  LocalControlProtocolHandler::RequestContext ctx;
  ctx.nowMs = 1000;
  ctx.effectiveUtcSeconds = 1796800100LL;
  ctx.rng = deterministicRng;
  ctx.espNowSend = [&](const std::string& nodeId, const uint8_t* data, size_t len) {
    sent.push_back({nodeId, std::string(reinterpret_cast<const char*>(data), len)});
    return true;
  };

  LocalGrant ownerGrant{
      "grant-owner-1", "uid-owner", "house_1", "CTRL_abcdef123456",
      "owner", "*", 1, 1796800000LL, 1797400000LL};
  uint8_t ownerKey[32] = {};
  assert(deriveUserGrantKey(cfg.controllerKey, ownerGrant, ownerKey));

  // 1. Wrong key fails GCM tag verification and consumes the challenge (replay blocked).
  const std::string ch1 = requestChallenge(handler, ctx);
  uint8_t wrongKey[32] = {};
  std::memset(wrongKey, 0x99, sizeof(wrongKey));
  const std::string badReq = buildEncryptedEnvelope(
      wrongKey, ch1, ownerGrant,
      "{\"op\":\"status\",\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\"}");
  const std::string badResp = handler.handleFrame(badReq, ctx);
  if (badResp.find("\"unauthorized\"") == std::string::npos) {
    std::fprintf(stderr, "Unexpected badResp: %s\n", badResp.c_str());
  }
  assert(badResp.find("\"unauthorized\"") != std::string::npos);

  // Replaying ch1 even with the real key must fail!
  const std::string replayReq = buildEncryptedEnvelope(
      ownerKey, ch1, ownerGrant,
      "{\"op\":\"status\",\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\"}");
  const std::string replayResp = handler.handleFrame(replayReq, ctx);
  assert(replayResp.find("\"replay-detected\"") != std::string::npos);

  // 2. Valid owner status succeeds and encrypts response under ownerKey.
  const std::string ch2 = requestChallenge(handler, ctx);
  const std::string okStatus = handler.handleFrame(
      buildEncryptedEnvelope(
          ownerKey, ch2, ownerGrant,
          "{\"op\":\"status\",\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\"}"),
      ctx);
  auto decryptedStatus = decryptResponse(ownerKey, ch2, okStatus);
  assert(decryptedStatus["ok"] == true);
  assert(decryptedStatus["houseId"] == "house_1");

  // 3. Member scoped to ROOM1_NODE cannot command ROOM2_NODE.
  LocalGrant memberGrant{
      "grant-member-1", "uid-member", "house_1", "CTRL_abcdef123456",
      "member", "ROOM1_NODE", 1, 1796800000LL, 1797400000LL};
  uint8_t memberKey[32] = {};
  assert(deriveUserGrantKey(cfg.controllerKey, memberGrant, memberKey));
  const std::string ch3 = requestChallenge(handler, ctx);
  const std::string memberDenied = handler.handleFrame(
      buildEncryptedEnvelope(
          memberKey, ch3, memberGrant,
          "{\"op\":\"cmd\",\"commandId\":\"123e4567-e89b-42d3-a456-426614174001\","
          "\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\","
          "\"nodeId\":\"ROOM2_NODE\",\"channel\":2,\"state\":\"ON\"}"),
      ctx);
  auto decDenied = decryptResponse(memberKey, ch3, memberDenied);
  assert(decDenied["ok"] == false);
  assert(decDenied["error"]["code"] == "permission-denied");
  assert(sent.empty());

  // 4. Expired grant is rejected.
  LocalGrant expiredGrant = ownerGrant;
  expiredGrant.expiresAt = 1796800050LL;
  uint8_t expiredKey[32] = {};
  assert(deriveUserGrantKey(cfg.controllerKey, expiredGrant, expiredKey));
  const std::string ch4 = requestChallenge(handler, ctx);
  const std::string expiredResp = handler.handleFrame(
      buildEncryptedEnvelope(
          expiredKey, ch4, expiredGrant,
          "{\"op\":\"status\",\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\"}"),
      ctx);
  assert(expiredResp.find("\"expired-credential\"") != std::string::npos);

  // 5. Rotated generation rejects old grant.
  cfg.localGeneration = 2;
  const std::string ch5 = requestChallenge(handler, ctx);
  const std::string rotatedResp = handler.handleFrame(
      buildEncryptedEnvelope(
          ownerKey, ch5, ownerGrant,
          "{\"op\":\"status\",\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\"}"),
      ctx);
  assert(rotatedResp.find("\"credential-rotated\"") != std::string::npos);
  std::printf("[PASS] testAuthenticationAndAuthorization\n");
}

void testCommandDeduplicationAckAndTimeouts() {
  ControllerLocalConfig cfg;
  cfg.enabled = true;
  cfg.houseId = "house_1";
  cfg.controllerId = "CTRL_abcdef123456";
  cfg.localGeneration = 1;
  cfg.minIssuedAt = 1796000000LL;
  cfg.hasKey = true;
  std::memset(cfg.controllerKey, 0x33, sizeof(cfg.controllerKey));

  CommandEngine engine;
  LocalControlProtocolHandler handler(cfg, engine);

  std::vector<std::pair<std::string, std::string>> espNowSent;
  std::vector<std::pair<std::string, std::string>> mqttPublished;

  auto espNowSend = [&](const std::string& nodeId, const uint8_t* data, size_t len) {
    espNowSent.push_back({nodeId, std::string(reinterpret_cast<const char*>(data), len)});
    return true;
  };
  auto publishEvent = [&](const std::string& nodeId, const std::string& payload) {
    mqttPublished.push_back({nodeId, payload});
  };

  LocalGrant ownerGrant{
      "grant-owner-1", "uid-owner", "house_1", "CTRL_abcdef123456",
      "owner", "*", 1, 1796800000LL, 1797400000LL};
  uint8_t ownerKey[32] = {};
  assert(deriveUserGrantKey(cfg.controllerKey, ownerGrant, ownerKey));

  // 1. Invalid command rejected.
  const auto invalid = engine.submit("mqtt", "ROOM9_NODE", "123e4567-e89b-42d3-a456-426614174010", 1, "ON", 1000, espNowSend);
  assert(invalid.status == CommandStatus::kFailed);
  assert(espNowSent.empty());

  // 2. Local command forwarded and correlated with Node RELAY_ACK -> executed!
  LocalControlProtocolHandler::RequestContext ctx;
  ctx.nowMs = 2000;
  ctx.effectiveUtcSeconds = 1796800100LL;
  ctx.rng = deterministicRng;
  ctx.espNowSend = espNowSend;
  const std::string cmdId1 = "123e4567-e89b-42d3-a456-426614174011";
  ctx.pumpWait = [&]() {
    engine.onEspNowTxResult("ROOM1_NODE", true, 2005);
    const std::string ack =
        "{\"cmdId\":\"" + cmdId1 + "\",\"channel\":1,\"state\":\"ON\",\"ok\":true}";
    assert(engine.onNodeAckJson("ROOM1_NODE", ack.c_str(), ack.size(), 2015, publishEvent));
  };

  const std::string ch1 = requestChallenge(handler, ctx);
  const std::string localCmdResp = handler.handleFrame(
      buildEncryptedEnvelope(
          ownerKey, ch1, ownerGrant,
          "{\"op\":\"cmd\",\"commandId\":\"" + cmdId1 + "\","
          "\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\","
          "\"nodeId\":\"ROOM1_NODE\",\"channel\":1,\"state\":\"ON\"}"),
      ctx);
  auto decCmd = decryptResponse(ownerKey, ch1, localCmdResp);
  assert(decCmd["ok"] == true);
  assert(decCmd["status"] == "executed");
  assert(decCmd["nodeAcked"] == true);
  assert(decCmd["confirmedState"] == "ON");
  assert(espNowSent.size() == 1);
  assert(espNowSent[0].first == "ROOM1_NODE");
  assert(mqttPublished.size() == 1);
  assert(mqttPublished[0].first == "ROOM1_NODE");

  // 3. Same cmdId arriving via MQTT is deduplicated (no second ESP-NOW TX).
  const auto mqttDup = engine.submit("mqtt", "ROOM1_NODE", cmdId1, 1, "ON", 2100, espNowSend);
  assert(mqttDup.status == CommandStatus::kDuplicate);
  assert(mqttDup.isDuplicate);
  assert(espNowSent.size() == 1);

  // 4. Node TX failure -> failed (node-unreachable).
  const std::string cmdId2 = "123e4567-e89b-42d3-a456-426614174012";
  ctx.nowMs = 3000;
  ctx.pumpWait = [&]() {
    engine.onEspNowTxResult("ROOM2_NODE", false, 3020);
  };
  const std::string ch2 = requestChallenge(handler, ctx);
  const std::string failResp = handler.handleFrame(
      buildEncryptedEnvelope(
          ownerKey, ch2, ownerGrant,
          "{\"op\":\"cmd\",\"commandId\":\"" + cmdId2 + "\","
          "\"houseId\":\"house_1\",\"controllerId\":\"CTRL_abcdef123456\","
          "\"nodeId\":\"ROOM2_NODE\",\"channel\":2,\"state\":\"OFF\"}"),
      ctx);
  auto decFail = decryptResponse(ownerKey, ch2, failResp);
  assert(decFail["ok"] == false);
  assert(decFail["status"] == "failed");
  assert(decFail["errorCode"] == "node-unreachable");

  // 5. ESP-NOW TX succeeds without Node RELAY_ACK -> forwarded_unconfirmed on timeout (not executed!).
  const std::string cmdId3 = "123e4567-e89b-42d3-a456-426614174013";
  const auto unconfirmed = engine.submit("mqtt", "ROOM2_NODE", cmdId3, 2, "ON", 4000, espNowSend);
  assert(unconfirmed.status == CommandStatus::kForwarding);
  engine.onEspNowTxResult("ROOM2_NODE", true, 4010);
  engine.pollTimeouts(5600);
  const auto afterTimeout = engine.statusOf(cmdId3);
  assert(afterTimeout.status == CommandStatus::kForwardedUnconfirmed);
  assert(afterTimeout.espNowSent == true);
  assert(afterTimeout.nodeAcked == false);

  // 6. Missing TX callback after timeout -> unknown.
  const std::string cmdId4 = "123e4567-e89b-42d3-a456-426614174014";
  assert(engine.submit("mqtt", "ROOM1_NODE", cmdId4, 1, "OFF", 6000, espNowSend).status == CommandStatus::kForwarding);
  engine.pollTimeouts(7600);
  assert(engine.statusOf(cmdId4).status == CommandStatus::kTimeout);

  std::printf("[PASS] testCommandDeduplicationAckAndTimeouts\n");
}

}  // namespace

int main() {
  testAuthenticationAndAuthorization();
  testCommandDeduplicationAckAndTimeouts();
  std::printf("All ESP32 local_control_engine host tests passed!\n");
  return 0;
}
