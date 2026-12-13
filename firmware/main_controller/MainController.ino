#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include <esp_heap_caps.h>
#include <ArduinoJson.h>
#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <mbedtls/md.h>
#include <ESPmDNS.h>
#include <time.h>
#include "local_control_engine.hpp"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

// ---------- EMQX Cloud Details ----------
const char* MQTT_HOST = "ab81af18.ala.asia-southeast1.emqxsl.com";
const int MQTT_PORT = 8883;
String mqttUsername;
String mqttPassword;

// Public Firebase Web API key copied from DefaultFirebaseOptions.web. This is
// project routing configuration, not an Admin or MQTT credential.
const char* FIREBASE_WEB_API_KEY = "AIzaSyDyViB6jCVE0mxUYpx-qnBCV8xePDhOp8U";
const char* WORKER_CLAIM_PATH = "/v1/controller/claims";
const char* WORKER_MQTT_CREDENTIALS_PATH = "/v1/controller/mqtt-credentials";
const char* WORKER_RECOVER_PATH = "/v1/controller/credentials/recover";
const char* WORKER_IDENTITY_MIGRATE_PATH = "/v1/controller/identity/migrate";
const char* WORKER_READINESS_PATH = "/v1/controller/readiness";
const char* WORKER_OPERATION_POLL_PATH = "/v1/controller/operations/poll";
const char* WORKER_LOCAL_CREDENTIALS_PATH = "/v1/controller/local-credentials";
const char* WORKER_COMMAND_RESULTS_PATH = "/v1/controller/command-results";
constexpr uint32_t CONTROLLER_POLL_INTERVAL_MS = 10000;
constexpr uint32_t READINESS_RETRY_INTERVAL_MS = 15000;
const char* FIREBASE_SIGN_IN_URL_PREFIX =
  "https://identitytoolkit.googleapis.com/v1/accounts:signInWithCustomToken?key=";
const char* FIREBASE_REFRESH_URL_PREFIX =
  "https://securetoken.googleapis.com/v1/token?key=";

// GTS Root R1, verified against the Google Trust Services repository. Keep
// this trust anchor separate from the existing EMQX CA certificate.
const char* firebase_ca_cert = R"EOF(
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlk28xsBNJiGuiFzANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjEwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjEwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQC2EQKLHuOhd5s73L+UPreVp0A8of2C+X0yBoJx9vaMf/vo
27xqLpeXo4xL+Sv2sfnOhB2x+cWX3u+58qPpvBKJXqeqUqv4IyfLpLGcY9vXmX7w
Cl7raKb0xlpHDU0QM+NOsROjyBhsS+z8CZDfnWQpJSMHobTSPS5g4M/SCYe7zUjw
TcLCeoiKu7rPWRnWr4+wB7CeMfGCwcDfLqZtbBkOtdh+JhpFAz2weaSUKK0Pfybl
qAj+lug8aJRT7oM6iCsVlgmy4HqMLnXWnOunVmSPlk9orj2XwoSPwLxAwAtcvfaH
szVsrBhQf4TgTM2S0yDpM7xSma8ytSmzJSq0SPly4cpk9+aCEI3oncKKiPo4Zor8
Y/kB+Xj9e1x3+naH+uzfsQ55lVe0vSbv1gHR6xYKu44LtcXFilWr06zqkUspzBmk
MiVOKvFlRNACzqrOSbTqn3yDsEB750Orp2yjj32JgfpMpf/VjsPOS+C12LOORc92
wO1AK/1TD7Cn1TsNsYqiA94xrcx36m97PtbfkSIS5r762DL8EGMUUXLeXdYWk70p
aDPvOmbsB4om3xPXV2V4J95eSRQAogB/mqghtqmxlbCluQ0WEdrHbEg8QOB+DVrN
VjzRlwW5y0vtOUucxD/SVRNuJLDWcfr0wbrM7Rv1/oFB2ACYPTrIrnqYNxgFlQID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQU5K8rJnEaK0gnhS9SZizv8IkTcT4wDQYJKoZIhvcNAQEMBQADggIBAJ+qQibb
C5u+/x6Wki4+omVKapi6Ist9wTrYggoGxval3sBOh2Z5ofmmWJyq+bXmYOfg6LEe
QkEzCzc9zolwFcq1JKjPa7XSQCGYzyI0zzvFIoTgxQ6KfF2I5DUkzps+GlQebtuy
h6f88/qBVRRiClmpIgUxPoLW7ttXNLwzldMXG+gnoot7TiYaelpkttGsN/H9oPM4
7HLwEXWdyzRSjeZ2axfG34arJ45JK3VmgRAhpuo+9K4l/3wV3s6MJT/KYnAK9y8J
ZgfIPxz88NtFMN9iiMG1D53Dn0reWVlHxYciNuaCp+0KueIHoI17eko8cdLiA6Ef
MgfdG+RCzgwARWGAtQsgWSl4vflVy2PFPEz0tv/bal8xa5meLMFrUKTX5hgUvYU/
Z6tGn6D/Qqc6f1zLXbBwHSs09dR2CQzreExZBfMzQsNhFRAbd03OIozUhfJFfbdT
6u9AWpQKXCBfTkBdYiJ23//OYb2MI3jSNwLgjt7RETeJ9r/tSQdirpLsQBqvFAnZ
0E6yove+7u7Y/9waLd64NnHi/Hm3lCXRSHNboTXns5lndcEZOitHTtNCjv0xyBZm
2tIMPNuzjsmhDYAPexZ3FL//2wmUspO8IFgV6dtxQ/PeEMMA3KgqlbbC1j+Qa3bb
bP6MvPJwNQzcmRk13NfIRmPVNnGuV/u3gm3c
-----END CERTIFICATE-----
)EOF";

// ISRG Root X1 is the trust anchor in the observed Cloudflare Workers.dev
// chain (Let's Encrypt YE1 -> Root YE -> ISRG Root X2 -> ISRG Root X1).
// Source: https://letsencrypt.org/certs/isrgrootx1.pem
const char* worker_ca_cert = R"EOF(
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
)EOF";


// ---------- Node MAC Addresses ----------

// Node 1
uint8_t NODE1_MAC[] = {
  0xC8, 0x85, 0x41, 0xC5, 0xE0, 0xD8
};

// Node 2
uint8_t NODE2_MAC[] = {
  0x20, 0x9B, 0xA9, 0x74, 0x3C, 0x38
};


// ---------- CA Certificate ----------

const char* ca_cert = R"EOF(
-----BEGIN CERTIFICATE-----
MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh
MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3
d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH
MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT
MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j
b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI
2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx
1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ
q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz
tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ
vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP
BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV
5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY
1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4
NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG
Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91
8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe
pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl
MrY=
-----END CERTIFICATE-----
)EOF";


// ---------- MQTT Setup ----------

WiFiClientSecure secureClient;
PubSubClient mqttClient(secureClient);
Preferences preferences;
WebServer provisioningServer(80);

String commandTopic;
String pirEventTopic;
String controllerControlTopic;
String houseId;
String controllerId;
String firebaseRefreshToken;
String firebaseIdToken;  // RAM only; never persisted or printed.
String pendingUnpairHouseId;  // Recovery routing metadata, not an active House assignment.
String unpairOperationId;
String unpairPhase;
String pendingRecoverySecret;  // Device-generated, short-lived; protected NVS only.
String volatilePairingToken;  // RAM only; never persisted.
int credentialGeneration = 0;
int mqttCredentialGeneration = 0;
uint32_t idTokenExpiresAtMs = 0;
bool firebaseSessionAuthenticated = false;
uint32_t nextMqttAttemptMs = 0;
uint32_t nextWifiAttemptMs = 0;
uint32_t nextAckAttemptMs = 0;
uint32_t nextPairingAttemptMs = 0;
uint32_t nextControllerPollMs = 0;
uint32_t nextReadinessAttemptMs = 0;
uint32_t nextMqttCredentialAttemptMs = 0;
bool wifiStarted = false;
bool espNowReady = false;
bool blePairingBusy = false;
bool recoveryAttemptMade = false;
bool preferencesReady = false;
bool pairingReadinessPending = false;
bool cloudPairingReady = false;
String provisionedWifiSsid;
String provisionedWifiPassword;
String setupPassword;
String provisioningNonce;
String provisioningChallenge;
uint32_t provisioningChallengeExpiresAt = 0;
bool provisioningChallengeUsed = true;
String provisioningSsid;
String provisioningPhase = "idle";
String provisioningError;
uint32_t provisioningNonceExpiresAt = 0;
uint32_t provisioningLockoutUntil = 0;
uint8_t provisioningAuthFailures = 0;
uint32_t provisioningStartedAt = 0;
uint32_t provisioningCompletedAt = 0;
uint32_t provisioningRetryAt = 0;
uint32_t wifiProvisioningStartedAt = 0;
bool provisioningServerStarted = false;
bool provisioningNonceUsed = false;
bool provisioningClaimQueued = false;
bool provisioningWifiCandidate = false;
uint32_t reprovisionButtonPressedAt = 0;
bool reprovisionButtonTriggered = false;
bool provisioningResetRequested = false;
String provisioningPairingToken;  // Volatile only; never logged or persisted.

static const char* BLE_SERVICE_UUID = "9b0a1000-6f2a-4d71-9c3e-2a4b5c6d7e80";
static const char* BLE_REQUEST_UUID = "9b0a1001-6f2a-4d71-9c3e-2a4b5c6d7e80";
static const char* BLE_RESULT_UUID = "9b0a1002-6f2a-4d71-9c3e-2a4b5c6d7e80";
BLECharacteristic* pairingResultCharacteristic = nullptr;
QueueHandle_t pairingRequestQueue = nullptr;
QueueHandle_t unpairMessageQueue = nullptr;

struct PairingRequestMessage {
  char token[44];
};

struct UnpairMessage {
  char payload[384];
};


// ---------- PIR Event Queue ----------

// Event message received from Node 2
struct PirEventMessage {
  char payload[200];
  uint8_t attempts;
  uint32_t retryAtMs;
};

QueueHandle_t pirEventQueue = nullptr;

// Set true only by app_main after the encrypted NVS API initializes and verifies.
bool NVS_STORAGE_AVAILABLE = false;
bool NVS_ENCRYPTION_AVAILABLE = false;
bool PROTECTED_NVS_AVAILABLE = false;

bool isMacControllerId(const String& value) {
  if (value.length() != 17 || !value.startsWith("CTRL_")) return false;
  for (size_t i = 5; i < value.length(); i++) {
    const char c = value[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

String deriveControllerId() {
  uint8_t mac[6] = {};
  WiFi.macAddress(mac);
  char value[18] = {};
  snprintf(value, sizeof(value), "CTRL_%02x%02x%02x%02x%02x%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(value);
}

bool validOperationId(const String& value) {
  if (value.length() < 32 || value.length() > 64) return false;
  for (size_t i = 0; i < value.length(); i++) {
    const char c = value[i];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

bool validPairingToken(const String& token) {
  if (token.length() != 43) return false;
  for (size_t i = 0; i < token.length(); i++) {
    const char c = token[i];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

String makeRecoverySecret() {
  uint8_t randomBytes[32] = {};
  esp_fill_random(randomBytes, sizeof(randomBytes));
  static const char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  char encoded[44] = {};
  uint32_t accumulator = 0;
  int bits = 0;
  size_t output = 0;
  for (uint8_t byte : randomBytes) {
    accumulator = (accumulator << 8) | byte;
    bits += 8;
    while (bits >= 6) {
      bits -= 6;
      encoded[output++] = alphabet[(accumulator >> bits) & 0x3f];
    }
  }
  if (bits > 0) encoded[output++] = alphabet[(accumulator << (6 - bits)) & 0x3f];
  memset(randomBytes, 0, sizeof(randomBytes));
  return String(encoded);
}

String urlEncode(const String& input) {
  static const char hex[] = "0123456789ABCDEF";
  String output;
  output.reserve(input.length() * 3);
  for (size_t i = 0; i < input.length(); i++) {
    const uint8_t c = static_cast<uint8_t>(input[i]);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      output += static_cast<char>(c);
    } else {
      output += '%';
      output += hex[(c >> 4) & 0x0f];
      output += hex[c & 0x0f];
    }
  }
  return output;
}

bool waitForTlsClock(uint32_t timeoutMs = 10000) {
  const uint32_t startedAt = millis();
  while (time(nullptr) < 1700000000 &&
         WiFi.status() == WL_CONNECTED &&
         static_cast<uint32_t>(millis() - startedAt) < timeoutMs) {
    delay(100);
  }
  if (time(nullptr) < 1700000000) {
    Serial.println("HTTPS skipped: system time is not synchronized.");
    return false;
  }
  return true;
}

bool postHttps(const char* caCertificate, const String& url, const String& body, const String& bearer,
               const char* contentType, String& responseBody, int& httpCode,
               uint32_t timeoutMs = 10000, uint32_t connectTimeoutMs = 8000) {
  httpCode = -1;
  if (WiFi.status() != WL_CONNECTED || !waitForTlsClock()) return false;
  Serial.printf("HTTPS preflight heap: free=%u largest_block=%u bytes.\n",
                static_cast<unsigned>(ESP.getFreeHeap()),
                static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)));
  // Give each HTTP operation its own TLS/socket state. HTTPClient::end()
  // closes its attached client, so a failed request must not leave reusable
  // transport state on a global WiFiClientSecure instance.
  WiFiClientSecure tlsClient;
  tlsClient.setCACert(caCertificate);
  tlsClient.setTimeout(timeoutMs);
  HTTPClient http;
  if (!http.begin(tlsClient, url)) {
    http.end();
    tlsClient.stop();
    return false;
  }
  http.setTimeout(timeoutMs);
  http.setConnectTimeout(connectTimeoutMs);
  http.addHeader("Content-Type", contentType);
  if (bearer.length() > 0) http.addHeader("Authorization", "Bearer " + bearer);
  httpCode = http.POST(body);
  if (httpCode < 0) {
    Serial.printf("HTTPS request diagnostic: result=%d (%s).\n", httpCode,
                  http.errorToString(httpCode).c_str());
    if (httpCode == HTTPC_ERROR_READ_TIMEOUT) {
      Serial.println("HTTPS transport connected; response read timed out.");
    }
  }
  if (httpCode > 0) responseBody = http.getString();
  http.end();
  tlsClient.stop();
  return httpCode >= 200 && httpCode < 300;
}

bool refreshFirebaseIdToken(bool force = false);

String workerUrl(const String& path) {
  String base = CONFIG_SMARTASSIST_WORKER_BASE_URL;
  base.trim();
  while (base.endsWith("/")) base.remove(base.length() - 1);
  if (!base.startsWith("https://") || base.length() <= 8 ||
      base.indexOf('@') >= 0 || base.indexOf('?') >= 0 ||
      base.indexOf('#') >= 0) return "";
  return base + path;
}

bool workerPost(const String& path, JsonDocument& data, const String& bearer,
                JsonDocument& response) {
  const String endpoint = workerUrl(path);
  if (endpoint.isEmpty()) {
    Serial.println("Worker URL is not configured; controller HTTP operation skipped.");
    return false;
  }
  String requestBody;
  serializeJson(data, requestBody);
  String responseBody;
  int httpCode = 0;
  // Worker operations execute multi-entity atomic Firestore transactions and Auth identity
  // provisioning across the public cloud. Allow a 20s read timeout (matching Flutter client).
  if (!postHttps(worker_ca_cert, endpoint, requestBody, bearer, "application/json",
                 responseBody, httpCode, 20000, 10000)) {
    Serial.printf("Worker HTTP request failed (%d).\n", httpCode);
    if (httpCode == HTTPC_ERROR_READ_TIMEOUT) {
      Serial.println("Worker HTTP request timed out waiting for server response.");
    } else if (httpCode < 0 && time(nullptr) >= 1700000000 && WiFi.status() == WL_CONNECTED) {
      Serial.println("Worker HTTPS transport failed before an HTTP response (TLS/network).");
    }
    return false;
  }
  const DeserializationError error = deserializeJson(response, responseBody);
  if (error || !response.is<JsonObject>() || response["error"].is<JsonObject>()) {
    Serial.println("Worker returned an error or invalid response.");
    return false;
  }
  return true;
}

bool provisionMqttCredentials() {
  if (!PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE || !preferencesReady ||
      houseId.isEmpty() || controllerId.isEmpty() || credentialGeneration <= 0 ||
      !refreshFirebaseIdToken()) return false;
  StaticJsonDocument<192> request;
  request["controllerId"] = controllerId;
  DynamicJsonDocument response(1024);
  if (!workerPost(WORKER_MQTT_CREDENTIALS_PATH, request, firebaseIdToken, response)) {
    Serial.println("Per-controller MQTT credential issuance is pending.");
    return false;
  }
  const String username = response["username"].as<String>();
  String password = response["password"].as<String>();
  const String expectedUsername = "sa_" + controllerId.substring(5) +
      "_g" + String(credentialGeneration);
  if (username != expectedUsername || password.length() < 32 ||
      response["credentialGeneration"] != credentialGeneration ||
      response["houseId"] != houseId) {
    password = "";
    response.clear();
    Serial.println("EMQX credential response validation failed.");
    return false;
  }
  response.clear();
  const bool staged =
      preferences.putString("mqtt_next_user", username) == username.length() &&
      preferences.putString("mqtt_next_pass", password) == password.length() &&
      preferences.putInt("mqtt_next_gen", credentialGeneration) > 0;
  if (!staged) {
    preferences.remove("mqtt_next_user");
    preferences.remove("mqtt_next_pass");
    preferences.remove("mqtt_next_gen");
    password = "";
    Serial.println("Protected MQTT credential persistence failed.");
    return false;
  }
  if (preferences.putString("mqtt_user", username) != username.length() ||
      preferences.putString("mqtt_pass", password) != password.length() ||
      preferences.putInt("mqtt_cred_gen", credentialGeneration) <= 0) {
    password = "";
    Serial.println("Protected MQTT credential commit deferred; staged data will recover after reboot.");
    return false;
  }
  preferences.remove("mqtt_next_user");
  preferences.remove("mqtt_next_pass");
  preferences.remove("mqtt_next_gen");
  mqttUsername = username;
  mqttPassword = password;
  mqttCredentialGeneration = credentialGeneration;
  password = "";
  Serial.println("Per-controller MQTT credentials stored in protected NVS.");
  return true;
}

void retryMqttCredentialProvisioning() {
  if (houseId.isEmpty() || controllerId.isEmpty() ||
      (mqttCredentialGeneration == credentialGeneration &&
       !mqttUsername.isEmpty() && !mqttPassword.isEmpty()) ||
      static_cast<int32_t>(millis() - nextMqttCredentialAttemptMs) < 0) return;
  nextMqttCredentialAttemptMs = millis() + 15000;
  provisionMqttCredentials();
}

bool signInWithCustomToken(const String& customToken, const String& expectedUid,
                           String& newRefreshToken, String& newIdToken,
                           int& tokenLifetimeSeconds) {
  StaticJsonDocument<2048> request;
  request["token"] = customToken;
  request["returnSecureToken"] = true;
  String body;
  serializeJson(request, body);
  String responseBody;
  int httpCode = 0;
  const String url = String(FIREBASE_SIGN_IN_URL_PREFIX) + FIREBASE_WEB_API_KEY;
  if (!postHttps(firebase_ca_cert, url, body, "", "application/json", responseBody, httpCode)) {
    Serial.printf("Firebase custom-token exchange failed (%d).\n", httpCode);
    return false;
  }
  DynamicJsonDocument response(4096);
  if (deserializeJson(response, responseBody) ||
      !response["localId"].is<const char*>() ||
      String(response["localId"].as<const char*>()) != expectedUid ||
      !response["refreshToken"].is<const char*>() ||
      !response["idToken"].is<const char*>() ||
      !response["expiresIn"].is<const char*>()) {
    Serial.println("Firebase custom-token response was invalid.");
    return false;
  }
  newRefreshToken = response["refreshToken"].as<String>();
  newIdToken = response["idToken"].as<String>();
  tokenLifetimeSeconds = atoi(response["expiresIn"].as<const char*>());
  return newRefreshToken.length() > 0 && newIdToken.length() > 0 &&
         tokenLifetimeSeconds > 0;
}

bool refreshFirebaseIdToken(bool force) {
  if (firebaseIdToken.length() > 0 && !force &&
      static_cast<int32_t>(idTokenExpiresAtMs - millis()) > 120000) {
    firebaseSessionAuthenticated = true;
    return true;
  }
  if (firebaseRefreshToken.isEmpty()) return false;
  const String url = String(FIREBASE_REFRESH_URL_PREFIX) + FIREBASE_WEB_API_KEY;
  const String body = "grant_type=refresh_token&refresh_token=" +
                      urlEncode(firebaseRefreshToken);
  String responseBody;
  int httpCode = 0;
  if (!postHttps(firebase_ca_cert, url, body, "", "application/x-www-form-urlencoded",
                 responseBody, httpCode)) {
    Serial.printf("Firebase ID-token refresh failed (%d).\n", httpCode);
    return false;
  }
  DynamicJsonDocument response(4096);
  if (deserializeJson(response, responseBody) ||
      !response["id_token"].is<const char*>() ||
      !response["refresh_token"].is<const char*>() ||
      !response["expires_in"].is<const char*>()) {
    Serial.println("Firebase refresh response was invalid.");
    return false;
  }
  const String rotated = response["refresh_token"].as<String>();
  const String newIdToken = response["id_token"].as<String>();
  const int lifetime = atoi(response["expires_in"].as<const char*>());
  if (rotated.isEmpty() || newIdToken.isEmpty() || lifetime <= 0) return false;
#if CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  firebaseRefreshToken = rotated;
  firebaseIdToken = newIdToken;
  idTokenExpiresAtMs = millis() + static_cast<uint32_t>(lifetime) * 1000UL;
  firebaseSessionAuthenticated = true;
  return true;
#else
  if (!PROTECTED_NVS_AVAILABLE || !preferencesReady ||
      preferences.putString("fb_refresh", rotated) != rotated.length()) {
    Serial.println("Protected refresh-token persistence unavailable.");
    return false;
  }
  firebaseRefreshToken = rotated;
  firebaseIdToken = newIdToken;
  idTokenExpiresAtMs = millis() + static_cast<uint32_t>(lifetime) * 1000UL;
  firebaseSessionAuthenticated = true;
  return true;
#endif
}

bool reportControllerReadiness() {
  if (!PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE ||
      !preferencesReady || houseId.isEmpty() || controllerId.isEmpty() ||
      credentialGeneration <= 0 || firebaseRefreshToken.isEmpty() ||
      mqttCredentialGeneration != credentialGeneration || mqttUsername.isEmpty() ||
      mqttPassword.isEmpty() ||
      !refreshFirebaseIdToken()) {
    return false;
  }
  StaticJsonDocument<192> request;
  request["controllerId"] = controllerId;
  request["storageMode"] = "encrypted_nvs";
  DynamicJsonDocument response(1024);
  if (!workerPost(WORKER_READINESS_PATH, request, firebaseIdToken, response) ||
      response["status"] != "cloud_ready" ||
      response["controllerId"] != controllerId ||
      response["houseId"] != houseId ||
      response["credentialGeneration"] != credentialGeneration) {
    Serial.println("Cloud pairing readiness confirmation is pending.");
    return false;
  }
  cloudPairingReady = true;
  pairingReadinessPending = false;
  provisioningPhase = mqttClient.connected() ? "complete" : "connecting_mqtt";
  if (provisioningPhase == "complete") provisioningCompletedAt = millis();
  Serial.println("Cloud pairing identity and protected storage confirmed.");
  return true;
}

void retryControllerReadiness() {
  if (houseId.isEmpty() || cloudPairingReady ||
      static_cast<int32_t>(millis() - nextReadinessAttemptMs) < 0) return;
  nextReadinessAttemptMs = millis() + READINESS_RETRY_INTERVAL_MS;
  pairingReadinessPending = true;
  reportControllerReadiness();
}

// ---------- Command engine, Node acknowledgements and outcome reporting ----------
//
// One CommandEngine validates, de-duplicates and correlates every relay
// command, whichever route (MQTT from the Worker, or the authenticated local
// endpoint) delivered it. Nothing is reported as executed until the Node
// returns an "ACK:" frame for the same command ID, Node and channel.

smartassist::CommandEngine commandEngine;
smartassist::ControllerLocalConfig localConfig;
smartassist::LocalControlProtocolHandler localHandler(localConfig, commandEngine);

constexpr uint16_t LOCAL_CONTROL_PORT = 8443;
constexpr size_t LOCAL_FRAME_MAX_BYTES = 2048;
constexpr uint32_t LOCAL_READ_TIMEOUT_MS = 2000;
WiFiServer localControlServer(LOCAL_CONTROL_PORT);
bool localServerStarted = false;
bool localMdnsStarted = false;
int localMdnsGeneration = 0;
bool localCredentialRefreshNeeded = true;
bool localControlRevoked = false;  // backend policy; cleared when it reports "active"
uint32_t nextLocalCredentialAttemptMs = 0;
uint32_t localWindowStartMs = 0;
uint16_t localFramesInWindow = 0;
uint16_t localAuthFailuresInWindow = 0;
uint32_t localLockoutUntilMs = 0;
int64_t utcFloorSeconds = 0;
uint32_t utcFloorSetAtMs = 0;
uint32_t nextUtcFloorPersistMs = 0;

enum NodeFrameKind : uint8_t { NODE_FRAME_TX = 1, NODE_FRAME_ACK = 2, NODE_FRAME_PIR = 3 };
struct NodeFrameMessage {
  uint8_t node;  // 1 = ROOM1_NODE, 2 = ROOM2_NODE
  uint8_t kind;
  uint8_t length;
  char payload[200];
};
QueueHandle_t nodeFrameQueue = nullptr;

struct PendingCommandReport {
  std::string commandId;
  std::string nodeId;
  int channel = -1;
  std::string status;
  std::string confirmedState;
  std::string errorCode;
  uint8_t attempts = 0;
};
struct PendingStateReport {
  std::string nodeId;
  int channel = -1;
  std::string state;
  std::string cause;
  uint8_t attempts = 0;
};
std::vector<PendingCommandReport> pendingCommandReports;
std::vector<PendingStateReport> pendingStateReports;
uint32_t nextReportFlushMs = 0;
uint8_t reportBackoffShift = 0;
constexpr size_t MAX_PENDING_REPORTS = 16;

const char* nodeIdForIndex(uint8_t node) {
  return node == 1 ? "ROOM1_NODE" : (node == 2 ? "ROOM2_NODE" : "");
}

uint8_t* macForNodeId(const std::string& nodeId) {
  if (nodeId == "ROOM1_NODE") return NODE1_MAC;
  if (nodeId == "ROOM2_NODE") return NODE2_MAC;
  return nullptr;
}

bool espNowSendToNode(const std::string& nodeId, const uint8_t* data, size_t length) {
  uint8_t* mac = macForNodeId(nodeId);
  if (!espNowReady || mac == nullptr || data == nullptr || length == 0 || length > 250) {
    return false;
  }
  const esp_err_t result = esp_now_send(mac, data, length);
  if (result != ESP_OK) {
    Serial.printf("ESP-NOW send to %s failed (%d).\n", nodeId.c_str(), static_cast<int>(result));
    return false;
  }
  Serial.printf("Command forwarded to %s; awaiting Node acknowledgement.\n", nodeId.c_str());
  return true;
}

bool isTerminalReportStatus(const std::string& status) {
  return status == "executed" || status == "failed" || status == "timeout";
}

void enqueueCommandReport(const std::string& commandId, const std::string& nodeId,
                          int channel, const std::string& status,
                          const std::string& confirmedState, const std::string& errorCode) {
  if (houseId.isEmpty()) return;
  for (auto& existing : pendingCommandReports) {
    if (existing.commandId != commandId) continue;
    // Never downgrade a final outcome to "accepted"; a late execution wins over timeout.
    if (status == "accepted" && isTerminalReportStatus(existing.status)) return;
    if (existing.status == "executed" || existing.status == "failed") return;
    existing.status = status;
    existing.confirmedState = confirmedState;
    existing.errorCode = errorCode;
    return;
  }
  if (pendingCommandReports.size() >= MAX_PENDING_REPORTS) {
    pendingCommandReports.erase(pendingCommandReports.begin());
  }
  PendingCommandReport report;
  report.commandId = commandId;
  report.nodeId = nodeId;
  report.channel = channel;
  report.status = status;
  report.confirmedState = confirmedState;
  report.errorCode = errorCode;
  pendingCommandReports.push_back(report);
  // Coalesce accepted+executed into one HTTPS request when the Node is fast.
  const uint32_t flushAt = millis() + 300;
  if (static_cast<int32_t>(nextReportFlushMs - flushAt) < 0 || pendingCommandReports.size() == 1) {
    nextReportFlushMs = flushAt;
  }
}

void enqueueStateReport(const std::string& nodeId, int channel, const std::string& state,
                        const std::string& cause) {
  if (houseId.isEmpty() || (channel != 1 && channel != 2) ||
      (state != "ON" && state != "OFF")) return;
  for (auto& existing : pendingStateReports) {
    if (existing.nodeId == nodeId && existing.channel == channel) {
      existing.state = state;  // only the latest observed state matters
      existing.cause = cause;
      return;
    }
  }
  if (pendingStateReports.size() >= 8) pendingStateReports.erase(pendingStateReports.begin());
  PendingStateReport report;
  report.nodeId = nodeId;
  report.channel = channel;
  report.state = state;
  report.cause = cause;
  pendingStateReports.push_back(report);
  if (static_cast<int32_t>(millis() - nextReportFlushMs) >= 0) nextReportFlushMs = millis() + 300;
}

void publishRelayEvent(const std::string& nodeId, const std::string& jsonPayload) {
  // Optional diagnostic copy on the House event topic (allowed by the ACL).
  if (!mqttClient.connected() || houseId.isEmpty() || !unpairPhase.isEmpty()) return;
  const String topic = "smartassist/" + houseId + "/" + String(nodeId.c_str()) + "/events";
  mqttClient.publish(topic.c_str(), jsonPayload.c_str());
}

void processFinalizedCommands() {
  for (const auto& done : commandEngine.drainFinalized()) {
    const bool executed = done.status == smartassist::CommandStatus::kExecuted;
    if (done.source == "mqtt") {
      enqueueCommandReport(done.commandId, done.nodeId, done.channel,
                           smartassist::workerStatusName(done.status),
                           executed ? done.confirmedState : "", done.errorCode);
    } else if (executed) {
      // Local commands have no Worker record; report the confirmed relay state.
      if (done.channel == 0) {
        enqueueStateReport(done.nodeId, 1, done.confirmedState, "local");
        enqueueStateReport(done.nodeId, 2, done.confirmedState, "local");
      } else {
        enqueueStateReport(done.nodeId, done.channel, done.confirmedState, "local");
      }
    }
  }
}

void handlePirStateFrame(const std::string& nodeId, const char* payload, size_t length) {
  StaticJsonDocument<256> event;
  if (deserializeJson(event, payload, length) || event["sensor"] != "PIR" ||
      event["device"] != "light") return;
  const String name = event["event"].as<String>();
  const String state = event["state"].as<String>();
  if ((name == "motion" && state == "ON") || (name == "motion_timeout" && state == "OFF")) {
    enqueueStateReport(nodeId, 2, state.c_str(), "pir");
  }
}

void processNodeFrames() {
  if (nodeFrameQueue == nullptr) return;
  NodeFrameMessage frame = {};
  for (int i = 0; i < 8 && xQueueReceive(nodeFrameQueue, &frame, 0) == pdTRUE; ++i) {
    const std::string nodeId = nodeIdForIndex(frame.node);
    if (nodeId.empty()) continue;
    const size_t length = frame.length < sizeof(frame.payload) ? frame.length : sizeof(frame.payload) - 1;
    if (frame.kind == NODE_FRAME_TX) {
      commandEngine.onEspNowTxResult(nodeId, frame.payload[0] == 1, millis());
    } else if (frame.kind == NODE_FRAME_ACK) {
      if (!commandEngine.onNodeAckJson(nodeId, frame.payload, length, millis(), publishRelayEvent)) {
        Serial.println("Node acknowledgement did not match a pending command; ignored.");
      }
    } else if (frame.kind == NODE_FRAME_PIR) {
      handlePirStateFrame(nodeId, frame.payload, length);
    }
  }
  commandEngine.pollTimeouts(millis());
  processFinalizedCommands();
}

void flushCommandReports() {
  if ((pendingCommandReports.empty() && pendingStateReports.empty()) ||
      static_cast<int32_t>(millis() - nextReportFlushMs) < 0) return;
  if (houseId.isEmpty() || controllerId.isEmpty() || !unpairPhase.isEmpty() ||
      WiFi.status() != WL_CONNECTED) {
    nextReportFlushMs = millis() + 5000;
    return;
  }
  if (!refreshFirebaseIdToken()) {
    nextReportFlushMs = millis() + 10000;
    return;
  }
  DynamicJsonDocument request(3072);
  request["controllerId"] = controllerId;
  JsonArray results = request.createNestedArray("results");
  JsonArray states = request.createNestedArray("states");
  const size_t resultCount = std::min<size_t>(pendingCommandReports.size(), 8);
  const size_t stateCount = std::min<size_t>(pendingStateReports.size(), 8);
  for (size_t i = 0; i < resultCount; ++i) {
    const auto& r = pendingCommandReports[i];
    JsonObject item = results.createNestedObject();
    item["commandId"] = r.commandId.c_str();
    item["status"] = r.status.c_str();
    item["nodeId"] = r.nodeId.c_str();
    item["channel"] = r.channel;
    if (!r.confirmedState.empty()) item["confirmedState"] = r.confirmedState.c_str();
    if (!r.errorCode.empty()) item["errorCode"] = r.errorCode.c_str();
  }
  for (size_t i = 0; i < stateCount; ++i) {
    const auto& s = pendingStateReports[i];
    JsonObject item = states.createNestedObject();
    item["nodeId"] = s.nodeId.c_str();
    item["channel"] = s.channel;
    item["state"] = s.state.c_str();
    item["cause"] = s.cause.c_str();
  }
  DynamicJsonDocument response(1536);
  if (workerPost(WORKER_COMMAND_RESULTS_PATH, request, firebaseIdToken, response)) {
    pendingCommandReports.erase(pendingCommandReports.begin(),
                                pendingCommandReports.begin() + resultCount);
    pendingStateReports.erase(pendingStateReports.begin(),
                              pendingStateReports.begin() + stateCount);
    reportBackoffShift = 0;
    nextReportFlushMs = millis() + 50;
    return;
  }
  // Bounded retries; the Worker derives TIMEOUT for anything never reported.
  for (size_t i = 0; i < resultCount; ++i) pendingCommandReports[i].attempts++;
  for (size_t i = 0; i < stateCount; ++i) pendingStateReports[i].attempts++;
  pendingCommandReports.erase(
      std::remove_if(pendingCommandReports.begin(), pendingCommandReports.end(),
                     [](const PendingCommandReport& r) { return r.attempts >= 6; }),
      pendingCommandReports.end());
  pendingStateReports.erase(
      std::remove_if(pendingStateReports.begin(), pendingStateReports.end(),
                     [](const PendingStateReport& s) { return s.attempts >= 6; }),
      pendingStateReports.end());
  if (reportBackoffShift < 5) reportBackoffShift++;
  nextReportFlushMs = millis() + (2000UL << reportBackoffShift);
}

// Submits a remote (MQTT) command through the shared engine and records the
// immediate outcome. Returns 1 when forwarded, 2 for a duplicate, 0 on failure.
int dispatchRemoteCommand(const char* nodeId, const byte* payload, unsigned int length) {
  StaticJsonDocument<192> request;
  if (payload == nullptr || length == 0 || length > 250 ||
      deserializeJson(request, payload, length) ||
      !request["cmdId"].is<const char*>() ||
      !request["channel"].is<int>() ||
      !request["state"].is<const char*>()) return 0;
  const std::string commandId = request["cmdId"].as<const char*>();
  const int channel = request["channel"].as<int>();
  const std::string state = request["state"].as<const char*>();
  const auto outcome = commandEngine.submit("mqtt", nodeId, commandId, channel, state,
                                            millis(), espNowSendToNode);
  switch (outcome.status) {
    case smartassist::CommandStatus::kDuplicate:
      Serial.println("Duplicate command ID ignored; not forwarded again.");
      return 2;
    case smartassist::CommandStatus::kForwarding:
      enqueueCommandReport(commandId, nodeId, channel, "accepted", "", "");
      return 1;
    default:
      if (smartassist::isSafeIdentifier(commandId, 32, 64)) {
        enqueueCommandReport(commandId, nodeId, channel, "failed", "",
                             outcome.errorCode.empty() ? "controller-rejected" : outcome.errorCode);
      }
      return 0;
  }
}

// ---------- Local control credential lifecycle ----------

int64_t effectiveUtcSeconds() {
  const time_t now = time(nullptr);
  if (now >= 1700000000) {
    utcFloorSeconds = static_cast<int64_t>(now);
    utcFloorSetAtMs = millis();
    if (preferencesReady && static_cast<int32_t>(millis() - nextUtcFloorPersistMs) >= 0) {
      // Non-secret monotonic floor so grant expiry still works after an
      // offline reboot. It can only under-estimate time by the power-off gap.
      preferences.putLong64("utc_floor", utcFloorSeconds);
      nextUtcFloorPersistMs = millis() + 10UL * 60UL * 1000UL;
    }
    return utcFloorSeconds;
  }
  if (utcFloorSeconds <= 0) return 0;
  return utcFloorSeconds + static_cast<int64_t>((millis() - utcFloorSetAtMs) / 1000UL);
}

void stopLocalDiscovery() {
  if (localMdnsStarted) {
    MDNS.end();
    localMdnsStarted = false;
  }
}

void clearLocalControl(bool persist) {
  memset(localConfig.controllerKey, 0, sizeof(localConfig.controllerKey));
  localConfig.hasKey = false;
  localConfig.enabled = false;
  localConfig.localGeneration = 0;
  localHandler.resetChallenges();
  stopLocalDiscovery();
  if (persist && preferencesReady) {
    preferences.remove("local_key");
    preferences.remove("local_gen");
    preferences.remove("local_min_iat");
    preferences.remove("local_house");
  }
}

void loadLocalControlState() {
  if (preferencesReady) {
    utcFloorSeconds = preferences.getLong64("utc_floor", 0);
    utcFloorSetAtMs = millis();
  }
#if CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  // Development Mode keeps the local control key RAM-only.
  clearLocalControl(false);
#else
  if (!PROTECTED_NVS_AVAILABLE || !preferencesReady || houseId.isEmpty() ||
      !unpairPhase.isEmpty() ||
      preferences.getString("local_house", "") != houseId) {
    clearLocalControl(preferencesReady && PROTECTED_NVS_AVAILABLE);
    return;
  }
  uint8_t key[32] = {};
  const int generation = preferences.getInt("local_gen", 0);
  if (preferences.getBytes("local_key", key, sizeof(key)) != sizeof(key) || generation <= 0) {
    memset(key, 0, sizeof(key));
    clearLocalControl(true);
    return;
  }
  memcpy(localConfig.controllerKey, key, sizeof(key));
  memset(key, 0, sizeof(key));
  localConfig.localGeneration = generation;
  localConfig.minIssuedAt = preferences.getLong64("local_min_iat", 0);
  localConfig.houseId = houseId.c_str();
  localConfig.controllerId = controllerId.c_str();
  localConfig.hasKey = true;
  localConfig.enabled = true;
  Serial.println("Local control credential restored from encrypted NVS.");
#endif
}

bool provisionLocalCredentials() {
  if (houseId.isEmpty() || controllerId.isEmpty() || credentialGeneration <= 0 ||
      !unpairPhase.isEmpty() || !refreshFirebaseIdToken()) return false;
#if !CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  if (!PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE || !preferencesReady) return false;
#endif
  StaticJsonDocument<160> request;
  request["controllerId"] = controllerId;
  DynamicJsonDocument response(768);
  if (!workerPost(WORKER_LOCAL_CREDENTIALS_PATH, request, firebaseIdToken, response)) {
    Serial.println("Local control credential issuance is pending.");
    return false;
  }
  std::vector<uint8_t> key;
  const bool valid =
      response["houseId"] == houseId && response["controllerId"] == controllerId &&
      response["localCredentialGeneration"].is<int>() &&
      response["localCredentialGeneration"].as<int>() >= 1 &&
      response["minIssuedAt"].is<int64_t>() && response["minIssuedAt"].as<int64_t>() >= 0 &&
      response["localSecret"].is<const char*>() &&
      smartassist::base64UrlDecode(response["localSecret"].as<const char*>(), key) &&
      key.size() == 32;
  if (!valid) {
    std::fill(key.begin(), key.end(), 0);
    response.clear();
    Serial.println("Local control credential response validation failed.");
    return false;
  }
  const int generation = response["localCredentialGeneration"].as<int>();
  const int64_t minIssuedAt = response["minIssuedAt"].as<int64_t>();
  response.clear();
#if !CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  if (preferences.putBytes("local_key", key.data(), key.size()) != key.size() ||
      preferences.putInt("local_gen", generation) == 0 ||
      preferences.putLong64("local_min_iat", minIssuedAt) == 0 ||
      preferences.putString("local_house", houseId) != houseId.length()) {
    std::fill(key.begin(), key.end(), 0);
    clearLocalControl(true);
    Serial.println("Protected local credential persistence failed.");
    return false;
  }
#endif
  memcpy(localConfig.controllerKey, key.data(), 32);
  std::fill(key.begin(), key.end(), 0);
  localConfig.localGeneration = generation;
  localConfig.minIssuedAt = minIssuedAt;
  localConfig.houseId = houseId.c_str();
  localConfig.controllerId = controllerId.c_str();
  localConfig.hasKey = true;
  localConfig.enabled = true;
  localHandler.resetChallenges();
  localCredentialRefreshNeeded = false;
  Serial.printf("Local control credential generation %d is active.\n", generation);
  return true;
}

void retryLocalCredentialProvisioning() {
  if ((localConfig.hasKey && !localCredentialRefreshNeeded) || localControlRevoked) return;
  if (houseId.isEmpty() || !unpairPhase.isEmpty() || WiFi.status() != WL_CONNECTED ||
      static_cast<int32_t>(millis() - nextLocalCredentialAttemptMs) < 0) return;
  nextLocalCredentialAttemptMs = millis() + 60000;
  provisionLocalCredentials();
}

// Applies the Worker's authoritative local-control policy (poll response or
// MQTT control message). Rotation and revocation invalidate every old grant.
void applyLocalControlPolicy(const String& status, int generation, int64_t minIssuedAt) {
  if (status == "revoked") {
    if (localConfig.hasKey) Serial.println("Local control revoked by the House owner/backend.");
    clearLocalControl(true);
    localCredentialRefreshNeeded = false;
    localControlRevoked = true;
    return;
  }
  if (status != "active" || generation <= 0) return;
  localControlRevoked = false;
  if (generation != localConfig.localGeneration || !localConfig.hasKey) {
    if (localConfig.hasKey) Serial.println("Local control credential rotated; refreshing.");
    clearLocalControl(true);
    localCredentialRefreshNeeded = true;
    nextLocalCredentialAttemptMs = millis();
    return;
  }
  if (minIssuedAt > localConfig.minIssuedAt) {
    localConfig.minIssuedAt = minIssuedAt;
#if !CONFIG_SMARTASSIST_DEVELOPMENT_MODE
    if (preferencesReady && PROTECTED_NVS_AVAILABLE) preferences.putLong64("local_min_iat", minIssuedAt);
#endif
  }
}

bool handleLocalControlMessage(JsonDocument& message) {
  if (message["type"] != "local_control") return false;
  if (message["houseId"] != houseId || message["controllerId"] != controllerId ||
      !message["action"].is<const char*>() || !message["localGeneration"].is<int>()) {
    Serial.println("Local control message validation failed.");
    return true;
  }
  const String action = message["action"].as<String>();
  const int64_t minIssuedAt = message["minIssuedAt"].is<int64_t>() ? message["minIssuedAt"].as<int64_t>() : 0;
  applyLocalControlPolicy(action == "revoke" ? "revoked" : "active",
                          message["localGeneration"].as<int>(), minIssuedAt);
  return true;
}

// ---------- Authenticated local endpoint (newline-framed JSON over TCP) ----------

void sendLocalReply(WiFiClient& client, const std::string& body) {
  client.print(body.c_str());
  client.print('\n');
  client.flush();
  client.stop();
}

bool localResponseIsAuthFailure(const std::string& response) {
  return response.find("\"unauthorized\"") != std::string::npos ||
         response.find("\"replay-detected\"") != std::string::npos ||
         response.find("\"expired-credential\"") != std::string::npos ||
         response.find("\"permission-denied\"") != std::string::npos;
}

void serviceLocalDiscovery() {
  const bool shouldAdvertise = localConfig.enabled && localConfig.hasKey &&
                               WiFi.status() == WL_CONNECTED && unpairPhase.isEmpty();
  if (!shouldAdvertise) {
    stopLocalDiscovery();
    return;
  }
  if (localMdnsStarted && localMdnsGeneration == localConfig.localGeneration) return;
  stopLocalDiscovery();
  String hostname = "smartassist-" + controllerId.substring(5);
  hostname.toLowerCase();
  if (!MDNS.begin(hostname.c_str())) {
    Serial.println("mDNS responder start failed; app will use its cached address.");
    return;
  }
  MDNS.addService("smartassist", "tcp", LOCAL_CONTROL_PORT);
  // Non-secret routing hints only.
  MDNS.addServiceTxt("smartassist", "tcp", "cid", controllerId.c_str());
  MDNS.addServiceTxt("smartassist", "tcp", "gen", String(localConfig.localGeneration).c_str());
  MDNS.addServiceTxt("smartassist", "tcp", "v", "1");
  localMdnsStarted = true;
  localMdnsGeneration = localConfig.localGeneration;
  Serial.printf("Local control advertised as %s.local:%u\n", hostname.c_str(), LOCAL_CONTROL_PORT);
}

void serviceLocalControl() {
  if (WiFi.status() != WL_CONNECTED) {
    stopLocalDiscovery();
    return;
  }
  if (!localServerStarted) {
    localControlServer.begin();
    localControlServer.setNoDelay(true);
    localServerStarted = true;
  }
  serviceLocalDiscovery();
  WiFiClient client = localControlServer.accept();
  if (!client) return;
  // Only the home network (station interface) may reach the endpoint, never
  // the provisioning SoftAP.
  if (!(client.localIP() == WiFi.localIP())) {
    client.stop();
    return;
  }
  const uint32_t now = millis();
  if (static_cast<uint32_t>(now - localWindowStartMs) > 60000) {
    localWindowStartMs = now;
    localFramesInWindow = 0;
    localAuthFailuresInWindow = 0;
  }
  if (static_cast<int32_t>(now - localLockoutUntilMs) < 0 || ++localFramesInWindow > 120) {
    sendLocalReply(client, "{\"v\":1,\"ok\":false,\"error\":{\"code\":\"resource-exhausted\","
                           "\"message\":\"Too many local requests. Wait and retry.\"}}");
    return;
  }
  std::string frame;
  frame.reserve(512);
  bool complete = false;
  const uint32_t startedAt = millis();
  while (client.connected() && static_cast<uint32_t>(millis() - startedAt) < LOCAL_READ_TIMEOUT_MS &&
         !complete && frame.size() <= LOCAL_FRAME_MAX_BYTES) {
    while (client.available() > 0) {
      const int c = client.read();
      if (c < 0) break;
      if (c == '\n') {
        complete = true;
        break;
      }
      frame.push_back(static_cast<char>(c));
      if (frame.size() > LOCAL_FRAME_MAX_BYTES) break;
    }
    if (!complete) delay(2);
  }
  if (!complete) {
    sendLocalReply(client, "{\"v\":1,\"ok\":false,\"error\":{\"code\":\"invalid-argument\","
                           "\"message\":\"Incomplete or oversized local frame.\"}}");
    return;
  }

  localConfig.houseId = houseId.c_str();
  localConfig.controllerId = controllerId.c_str();
  localConfig.wifiConnected = WiFi.status() == WL_CONNECTED;
  localConfig.mqttConnected = mqttClient.connected();
  if (!unpairPhase.isEmpty()) localConfig.enabled = false;

  smartassist::LocalControlProtocolHandler::RequestContext ctx;
  ctx.nowMs = millis();
  ctx.effectiveUtcSeconds = effectiveUtcSeconds();
  ctx.rng = [](uint8_t* buffer, size_t length) { esp_fill_random(buffer, length); };
  ctx.espNowSend = espNowSendToNode;
  ctx.pumpWait = []() {
    // Wait (bounded) for the Node acknowledgement so the reply carries the
    // real outcome; other commands' outcomes are processed meanwhile.
    const uint32_t waitStarted = millis();
    while (commandEngine.hasActivePending() &&
           static_cast<uint32_t>(millis() - waitStarted) <
               smartassist::CommandEngine::kAckTimeoutMs + 100) {
      processNodeFrames();
      delay(5);
    }
    processNodeFrames();
  };
  const std::string response = localHandler.handleFrame(frame, ctx);
  std::fill(frame.begin(), frame.end(), '\0');
  if (localResponseIsAuthFailure(response) && ++localAuthFailuresInWindow >= 10) {
    localLockoutUntilMs = millis() + 60000;
    Serial.println("Local control locked for 60 s after repeated authentication failures.");
  }
  sendLocalReply(client, response);
}

bool persistPairing(const String& newHouseId, const String& newControllerId,
                    const String& newRefreshToken, int newGeneration) {
#if CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  if (!NVS_STORAGE_AVAILABLE || !preferencesReady) return false;
#else
  if (!PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE || !preferencesReady) return false;
#endif
  if (!houseId.isEmpty() &&
      (houseId != newHouseId || controllerId != newControllerId)) return false;
  if (!controllerId.isEmpty() && controllerId != newControllerId) return false;
  if (newHouseId.isEmpty() || !isMacControllerId(newControllerId) ||
      newRefreshToken.isEmpty() || newGeneration <= 0) return false;

#if CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  // Only non-secret identity metadata may survive reboot in development.
  if (preferences.putString("controller_id", newControllerId) != newControllerId.length() ||
      preferences.putInt("cred_gen", newGeneration) <= 0 ||
      preferences.putString("house_id", newHouseId) != newHouseId.length()) return false;
#else
  // Write an inactive staging record first. House ID is the final active marker.
  if (preferences.putString("stage_house", newHouseId) != newHouseId.length() ||
      preferences.putString("stage_ctrl", newControllerId) != newControllerId.length() ||
      preferences.putString("stage_refresh", newRefreshToken) != newRefreshToken.length() ||
      preferences.putInt("stage_gen", newGeneration) <= 0 ||
      preferences.putBool("stage_ready", true) == false) return false;
  if (preferences.putString("controller_id", newControllerId) != newControllerId.length() ||
      preferences.putString("fb_refresh", newRefreshToken) != newRefreshToken.length() ||
      preferences.putInt("cred_gen", newGeneration) <= 0 ||
      preferences.putString("house_id", newHouseId) != newHouseId.length()) return false;
  preferences.remove("stage_house");
  preferences.remove("stage_ctrl");
  preferences.remove("stage_refresh");
  preferences.remove("stage_gen");
  preferences.remove("stage_ready");
#endif
  controllerId = newControllerId;
  firebaseRefreshToken = newRefreshToken;
  credentialGeneration = newGeneration;
  houseId = newHouseId;
  return true;
}

void loadPersistentIdentity() {
  if (!NVS_STORAGE_AVAILABLE || !preferences.begin("smartassist", false)) {
    Serial.println("Pairing disabled: NVS storage is unavailable.");
    return;
  }
  preferencesReady = true;
#if !CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  if (PROTECTED_NVS_AVAILABLE) {
    // Broker credentials are provisioned per controller into encrypted NVS.
    mqttUsername = preferences.getString("mqtt_user", "");
    mqttPassword = preferences.getString("mqtt_pass", "");
    mqttCredentialGeneration = preferences.getInt("mqtt_cred_gen", 0);
    setupPassword = preferences.getString("setup_pass", "");
    provisionedWifiSsid = preferences.getString("wifi_ssid", "");
    provisionedWifiPassword = preferences.getString("wifi_pass", "");
    // Discard an interrupted attempt but retain the previous known-good network.
    preferences.remove("wifi_next_ssid");
    preferences.remove("wifi_next_pass");
  }
#else
  // Development Mode never loads or persists broker credentials in NVS.
  mqttUsername = "";
  mqttPassword = "";
  setupPassword = "";
  provisionedWifiSsid = "";
  provisionedWifiPassword = "";
#endif
  constexpr const char* STORAGE_PROBE_KEY = "storage_probe";
  constexpr uint8_t STORAGE_PROBE_VALUE = 0xA7;
  if (preferences.putUChar(STORAGE_PROBE_KEY, STORAGE_PROBE_VALUE) != sizeof(uint8_t) ||
      preferences.getUChar(STORAGE_PROBE_KEY, 0) != STORAGE_PROBE_VALUE) {
    preferences.remove(STORAGE_PROBE_KEY);
    preferences.end();
    preferencesReady = false;
    NVS_STORAGE_AVAILABLE = false;
    NVS_ENCRYPTION_AVAILABLE = false;
    PROTECTED_NVS_AVAILABLE = false;
    Serial.println("Pairing disabled: NVS read/write probe failed.");
    return;
  }
  preferences.remove(STORAGE_PROBE_KEY);
#if !CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  // Recover a complete staging record only when no active House assignment exists.
  const String stagedHouse = preferences.getString("stage_house", "");
  if (preferences.getBool("stage_ready", false) &&
      preferences.getString("house_id", "").isEmpty() &&
      !stagedHouse.isEmpty()) {
    const String stagedController = preferences.getString("stage_ctrl", "");
    const String stagedRefresh = preferences.getString("stage_refresh", "");
    const int stagedGeneration = preferences.getInt("stage_gen", 0);
    const String currentController = preferences.getString("controller_id", "");
    if ((currentController.isEmpty() || currentController == stagedController) &&
        isMacControllerId(stagedController) && !stagedRefresh.isEmpty() &&
        stagedGeneration > 0) {
      preferences.putString("controller_id", stagedController);
      preferences.putString("fb_refresh", stagedRefresh);
      preferences.putInt("cred_gen", stagedGeneration);
      preferences.putString("house_id", stagedHouse);
    }
  }
#endif
  houseId = preferences.getString("house_id", "");
  controllerId = preferences.getString("controller_id", "");
#if CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  // Never read credentials or recovery material from ordinary NVS.
  firebaseRefreshToken = "";
  pendingRecoverySecret = "";
  unpairOperationId = "";
  unpairPhase = "";
  pendingUnpairHouseId = "";
  credentialGeneration = preferences.getInt("cred_gen", 0);
#else
  firebaseRefreshToken = preferences.getString("fb_refresh", "");
  credentialGeneration = preferences.getInt("cred_gen", 0);
  pendingUnpairHouseId = preferences.getString("unpair_house", "");
  unpairOperationId = preferences.getString("unpair_op", "");
  unpairPhase = preferences.getString("unpair_phase", "");
  pendingRecoverySecret = preferences.getString("pair_recover", "");
  if (!pendingRecoverySecret.isEmpty() && !validPairingToken(pendingRecoverySecret)) {
    preferences.remove("pair_recover");
    pendingRecoverySecret = "";
  }
  if (!controllerId.isEmpty() && !isMacControllerId(controllerId)) {
    Serial.println("Stored controller identity is invalid; pairing is disabled.");
    controllerId = "";
  }
  if (!unpairOperationId.isEmpty() && !validOperationId(unpairOperationId)) {
    Serial.println("Stored unpair recovery record is invalid; refusing recovery.");
    unpairPhase = "invalid";
  }
  if (!unpairPhase.isEmpty() && unpairPhase != "prepared" &&
      unpairPhase != "commit" && unpairPhase != "invalid") {
    Serial.println("Stored unpair phase is invalid; refusing House operations.");
    unpairPhase = "invalid";
  }
  if (unpairPhase == "commit") {
    if (pendingUnpairHouseId.isEmpty() || unpairOperationId.isEmpty()) {
      unpairPhase = "invalid";
    } else {
      // Commit is durable before clearing; recover a reset between those writes.
      preferences.remove("house_id");
      houseId = "";
    }
  }
  const int stagedMqttGeneration = preferences.getInt("mqtt_next_gen", 0);
  const String stagedMqttUsername = preferences.getString("mqtt_next_user", "");
  const String stagedMqttPassword = preferences.getString("mqtt_next_pass", "");
  if (stagedMqttGeneration == credentialGeneration &&
      !stagedMqttUsername.isEmpty() && !stagedMqttPassword.isEmpty()) {
    preferences.putString("mqtt_user", stagedMqttUsername);
    preferences.putString("mqtt_pass", stagedMqttPassword);
    preferences.putInt("mqtt_cred_gen", stagedMqttGeneration);
    mqttUsername = stagedMqttUsername;
    mqttPassword = stagedMqttPassword;
    mqttCredentialGeneration = stagedMqttGeneration;
  }
  preferences.remove("mqtt_next_user");
  preferences.remove("mqtt_next_pass");
  preferences.remove("mqtt_next_gen");
  if (mqttCredentialGeneration != credentialGeneration) {
    mqttUsername = "";
    mqttPassword = "";
  }
  if (!houseId.isEmpty() &&
      (!isMacControllerId(controllerId) || firebaseRefreshToken.isEmpty() ||
       credentialGeneration <= 0)) {
    Serial.println("Stored paired identity is incomplete; House operations disabled.");
    unpairPhase = "invalid";
  } else if (!houseId.isEmpty() && !pendingRecoverySecret.isEmpty()) {
    // A complete staged refresh token survived a reset; discard the recovery secret.
    preferences.remove("pair_recover");
    pendingRecoverySecret = "";
  }
#endif
  if (controllerId.isEmpty()) controllerId = deriveControllerId();
}

void sendBleFailure(const char* code) {
  if (pairingResultCharacteristic == nullptr) return;
  StaticJsonDocument<160> response;
  response["v"] = 1;
  response["ok"] = false;
  response["error"]["code"] = code;
  String encoded;
  serializeJson(response, encoded);
  pairingResultCharacteristic->setValue(encoded.c_str());
  pairingResultCharacteristic->notify();
}

void sendBlePairingSuccess(const String& assignedHouseId, const String& assignedControllerId) {
  if (pairingResultCharacteristic == nullptr) return;
  StaticJsonDocument<320> response;
  response["v"] = 1;
  response["ok"] = true;
  JsonObject result = response.createNestedObject("result");
  result["houseId"] = assignedHouseId;
  result["controllerId"] = assignedControllerId;
  result["status"] = "paired";
  String encoded;
  serializeJson(response, encoded);
  // Flutter has no notification chunk reassembly; do not send a truncated result.
  if (encoded.length() > 182) {
    Serial.println("BLE result exceeds negotiated MTU contract.");
    sendBleFailure("response-too-large");
    return;
  }
  pairingResultCharacteristic->setValue(encoded.c_str());
  pairingResultCharacteristic->notify();
}

class PairingRequestCallbacks final : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* characteristic) override {
    const String value = characteristic->getValue();
    if (value.isEmpty() || value.length() > 128) {
      Serial.println("BLE pairing request rejected: invalid request size.");
      sendBleFailure("invalid-argument");
      return;
    }
    if (pairingRequestQueue == nullptr) {
      Serial.println("BLE pairing request queue unavailable.");
      sendBleFailure("unavailable");
      return;
    }
    StaticJsonDocument<160> request;
    const DeserializationError error = deserializeJson(request, value.c_str(), value.length());
    if (error || request["v"] != 1 || !request["token"].is<const char*>()) {
      Serial.println("BLE pairing request rejected: invalid request format.");
      sendBleFailure("invalid-argument");
      return;
    }
    const String token = request["token"].as<String>();
    if (!validPairingToken(token)) {
      Serial.println("BLE pairing request rejected: invalid pairing token format.");
      sendBleFailure("invalid-argument");
      return;
    }
    Serial.println("BLE pairing request received and validated.");
    if (blePairingBusy) {
      Serial.println("BLE pairing request rejected: a pairing operation is already active.");
      sendBleFailure("unavailable");
      return;
    }
    PairingRequestMessage message = {};
    memcpy(message.token, token.c_str(), token.length());
    message.token[token.length()] = '\0';
    if (xQueueSend(pairingRequestQueue, &message, 0) != pdTRUE) {
      Serial.println("BLE pairing request queue failed.");
      sendBleFailure("unavailable");
    } else {
      Serial.println("BLE pairing request enqueued.");
    }
    // The handler processes this capability in RAM; persistence is mode-specific.
  }
};

class PairingServerCallbacks final : public BLEServerCallbacks {
  void onDisconnect(BLEServer*) override {
    BLEDevice::startAdvertising();
  }
};

void startPairingBle() {
  BLEDevice::init("SmartAssist Main");
  BLEDevice::setMTU(185);
  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new PairingServerCallbacks());
  BLEService* service = server->createService(BLE_SERVICE_UUID);
  BLECharacteristic* request = service->createCharacteristic(
      BLE_REQUEST_UUID, BLECharacteristic::PROPERTY_WRITE);
  request->setCallbacks(new PairingRequestCallbacks());
  pairingResultCharacteristic = service->createCharacteristic(
      BLE_RESULT_UUID,
      BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_INDICATE);
  pairingResultCharacteristic->addDescriptor(new BLE2902());
  service->start();
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(BLE_SERVICE_UUID);
  advertising->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.println("Main Controller BLE pairing service ready.");
}

bool parseUtcIso8601(const char* value, time_t& result) {
  if (value == nullptr || strlen(value) < 20 || value[19] != 'Z') return false;
  int year, month, day, hour, minute, second;
  if (sscanf(value, "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day,
             &hour, &minute, &second) != 6) return false;
  if (year < 2024 || month < 1 || month > 12 || day < 1 || day > 31 ||
      hour > 23 || minute > 59 || second > 60) return false;
  struct tm parsed = {};
  parsed.tm_year = year - 1900;
  parsed.tm_mon = month - 1;
  parsed.tm_mday = day;
  parsed.tm_hour = hour;
  parsed.tm_min = minute;
  parsed.tm_sec = second;
  result = mktime(&parsed);  // setup() fixes TZ to UTC.
  return result > 0;
}

bool acknowledgeUnpair(bool completed) {
  if (unpairOperationId.isEmpty() || controllerId.isEmpty() ||
      firebaseRefreshToken.isEmpty() || !PROTECTED_NVS_AVAILABLE ||
      !NVS_ENCRYPTION_AVAILABLE || !preferencesReady) return false;
  if (!refreshFirebaseIdToken()) return false;
  StaticJsonDocument<256> data;
  data["controllerId"] = controllerId;
  DynamicJsonDocument response(2048);
  const String path = "/v1/controller/unpair-operations/" +
      urlEncode(unpairOperationId) + (completed ? "/completed" : "/prepared");
  const bool ok = workerPost(path, data, firebaseIdToken, response);
  if (!ok) return false;
  JsonObject result = response.as<JsonObject>();
  const char* expectedStatus = completed ? "completed" : "prepared";
  if (result["status"] != expectedStatus ||
      result["operationId"] != unpairOperationId ||
      result["controllerId"] != controllerId) {
    Serial.println("Unpair acknowledgement response did not match the pending operation.");
    return false;
  }

  if (!completed) {
    unpairPhase = "prepared";
    return preferences.putString("unpair_phase", unpairPhase) == unpairPhase.length();
  }

  // A confirmed response is the only point at which local recovery state and
  // the old device refresh token are removed.
  preferences.remove("unpair_op");
  preferences.remove("unpair_phase");
  preferences.remove("unpair_house");
  preferences.remove("fb_refresh");
  if (PROTECTED_NVS_AVAILABLE) {
    preferences.remove("mqtt_user");
    preferences.remove("mqtt_pass");
  }
  mqttUsername = "";
  mqttPassword = "";
  unpairOperationId = "";
  unpairPhase = "";
  pendingUnpairHouseId = "";
  firebaseRefreshToken = "";
  firebaseIdToken = "";
  idTokenExpiresAtMs = 0;
  firebaseSessionAuthenticated = false;
  if (mqttClient.connected()) mqttClient.disconnect();
  Serial.println("Main Controller unpair completed and confirmed.");
  return true;
}

void receiveUnpairControl(const byte* payload, unsigned int length) {
  if (payload == nullptr || length == 0 || length >= 384) return;
  DynamicJsonDocument message(768);
  if (!deserializeJson(message, payload, length) && message["v"] == 1 &&
      handleLocalControlMessage(message)) {
    return;
  }
  if (message["v"] != 1 ||
      message["type"] != "unpair" || !message["phase"].is<const char*>() ||
      !message["operationId"].is<const char*>() ||
      !message["houseId"].is<const char*>() ||
      !message["controllerId"].is<const char*>() ||
      !message["expiresAt"].is<const char*>()) {
    Serial.println("Invalid controller control message ignored.");
    return;
  }
  const String phase = message["phase"].as<String>();
  const String opId = message["operationId"].as<String>();
  const String requestedHouse = message["houseId"].as<String>();
  const String requestedController = message["controllerId"].as<String>();
  time_t expiresAt = 0;
  if (!validOperationId(opId) || requestedController != controllerId ||
      requestedHouse.isEmpty() ||
      (requestedHouse != houseId && requestedHouse != pendingUnpairHouseId) ||
      !parseUtcIso8601(message["expiresAt"].as<const char*>(), expiresAt)) {
    Serial.println("Controller control identity/operation validation failed.");
    return;
  }

  if (phase == "prepare") {
    if (unpairPhase.isEmpty()) {
      const time_t now = time(nullptr);
      if (now < 1700000000 || now >= expiresAt || houseId != requestedHouse ||
          !preferencesReady || !PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE) {
        Serial.println("Prepare cannot be safely accepted yet.");
        return;
      }
      // Persist the exact operation and House before acknowledging preparation.
      if (preferences.putString("unpair_house", houseId) != houseId.length() ||
          preferences.putString("unpair_op", opId) != opId.length() ||
          preferences.putString("unpair_phase", "prepared") != 8) {
        Serial.println("Could not persist unpair preparation; no acknowledgement sent.");
        return;
      }
      pendingUnpairHouseId = houseId;
      unpairOperationId = opId;
      unpairPhase = "prepared";
      if (mqttClient.connected() && !commandTopic.isEmpty()) {
        mqttClient.unsubscribe(commandTopic.c_str());
      }
      // Stop local control and pending House reports as soon as unpair is durable.
      clearLocalControl(true);
      localCredentialRefreshNeeded = false;
      pendingCommandReports.clear();
      pendingStateReports.clear();
    } else if (opId != unpairOperationId || requestedHouse != pendingUnpairHouseId ||
               (unpairPhase != "prepared" && unpairPhase != "commit")) {
      Serial.println("Conflicting prepare operation ignored.");
      return;
    }
    // Replays are safe: backend prepared acknowledgements are idempotent.
    acknowledgeUnpair(false);
    return;
  }

  if (phase == "commit") {
    if (unpairPhase != "prepared" && unpairPhase != "commit") return;
    if (opId != unpairOperationId || requestedHouse != pendingUnpairHouseId) return;
    if (unpairPhase != "commit") {
      if (preferences.putString("unpair_phase", "commit") != 6) {
        Serial.println("Could not persist unpair commit state; commit deferred.");
        return;
      }
      unpairPhase = "commit";
      // Preserve the House only as pending operation routing metadata.
      preferences.remove("house_id");
      houseId = "";
      clearLocalControl(true);
      localCredentialRefreshNeeded = false;
      if (mqttClient.connected() && !commandTopic.isEmpty()) {
        mqttClient.unsubscribe(commandTopic.c_str());
      }
    }
    // Do not expire a prepared commit: backend prepared operations remain
    // retryable after expiresAt. Keep op/House/refresh token until response.
    nextAckAttemptMs = millis() + 5000;
    acknowledgeUnpair(true);
    return;
  }
  Serial.println("Unknown controller control phase ignored.");
}

void processPairingRequests() {
  if (pairingRequestQueue == nullptr || blePairingBusy ||
      static_cast<int32_t>(millis() - nextPairingAttemptMs) < 0) return;
  PairingRequestMessage request = {};
  String token;
  bool haveNewPairingRequest = false;
  if (xQueueReceive(pairingRequestQueue, &request, 0) == pdTRUE) {
    token = String(request.token);
    memset(request.token, 0, sizeof(request.token));
    haveNewPairingRequest = true;
  } else if (volatilePairingToken.isEmpty() &&
             !pendingRecoverySecret.isEmpty() && !recoveryAttemptMade) {
    // Durable recovery is attempted once per boot. Subsequent attempts need
    // an explicit BLE request rather than an automatic loop retry.
    recoveryAttemptMade = true;
  } else {
    return;
  }
  if (haveNewPairingRequest && !volatilePairingToken.isEmpty() &&
      token != volatilePairingToken) {
    Serial.println("Pairing retry rejected: a different pairing request is pending.");
    sendBleFailure("failed-precondition");
    return;
  }
  blePairingBusy = true;
  nextPairingAttemptMs = millis() + 25000;

  if (!PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE || !preferencesReady) {
    sendBleFailure("failed-precondition");
    Serial.println("Pairing refused: encrypted NVS is required before claiming a House.");
    blePairingBusy = false;
    return;
  }
  const bool identityMigrationRequest = !houseId.isEmpty() &&
      haveNewPairingRequest && !token.isEmpty() && unpairPhase.isEmpty();
  if ((!houseId.isEmpty() && !identityMigrationRequest) || !unpairPhase.isEmpty()) {
    Serial.println("Pairing failed: controller is already paired or has pending recovery.");
    sendBleFailure("already-exists");
    blePairingBusy = false;
    return;
  }
  if ((!token.isEmpty() && !validPairingToken(token)) || !isMacControllerId(controllerId)) {
    Serial.println("Pairing failed: pairing token or controller identity is invalid.");
    sendBleFailure("invalid-argument");
    blePairingBusy = false;
    return;
  }

  if (haveNewPairingRequest) {
    pendingRecoverySecret = makeRecoverySecret();
    if (!validPairingToken(pendingRecoverySecret) ||
        preferences.putString("pair_recover", pendingRecoverySecret) != pendingRecoverySecret.length()) {
      sendBleFailure("credential-persistence-failed");
      blePairingBusy = false;
      return;
    }
    volatilePairingToken = token;
  }

  StaticJsonDocument<256> data;
  data["controllerId"] = controllerId;
  DynamicJsonDocument claimResponse(8192);
  bool claimOk = false;
  if (identityMigrationRequest) {
    data["token"] = token;
    data["recoverySecret"] = pendingRecoverySecret;
    Serial.println("Owner-authorized controller identity migration started.");
    claimOk = workerPost(WORKER_IDENTITY_MIGRATE_PATH, data, "", claimResponse);
  } else if (!token.isEmpty()) {
    data["token"] = token;
    data["recoverySecret"] = pendingRecoverySecret;
    Serial.println("Worker claim request started.");
    claimOk = workerPost(WORKER_CLAIM_PATH, data, "", claimResponse);
  } else {
    data["recoverySecret"] = pendingRecoverySecret;
    Serial.println("Worker credential recovery request started.");
    claimOk = workerPost(WORKER_RECOVER_PATH, data, "", claimResponse);
  }
  Serial.printf("Worker claim HTTP result: %s.\n", claimOk ? "success" : "failure");
  if (!claimOk) {
    Serial.println("Pairing failed: Worker claim was not accepted.");
    sendBleFailure(token.isEmpty() ? "credential-recovery-pending" : "claim-failed");
    blePairingBusy = false;
    return;
  }
  JsonObject result = claimResponse.as<JsonObject>();
  JsonObject credential = result["deviceCredential"].as<JsonObject>();
  const String assignedHouse = result["houseId"].as<String>();
  const String returnedController = result["controllerId"].as<String>();
  const String status = result["status"].as<String>();
  String customToken = credential["customToken"].as<String>();
  const String authUid = credential["authUid"].as<String>();
  const int generation = credential["credentialGeneration"] | 0;
  const String expectedAuthUid = "smartassist-controller-" + controllerId;
  if (assignedHouse.isEmpty() || assignedHouse.length() > 128 ||
      returnedController != controllerId || status != "paired" ||
      authUid != expectedAuthUid || customToken.isEmpty() || generation <= 0) {
    Serial.println("Pairing failed: Worker claim response validation failed.");
    sendBleFailure("invalid-result");
    blePairingBusy = false;
    return;
  }

  String newRefreshToken;
  String newIdToken;
  int lifetime = 0;
  Serial.println("Firebase custom-token exchange started.");
  const bool signedIn = signInWithCustomToken(customToken, authUid,
                                              newRefreshToken, newIdToken, lifetime);
  Serial.printf("Firebase custom-token exchange result: %s.\n", signedIn ? "success" : "failure");
  // Minimize custom-token lifetime in RAM; never store or log it.
  customToken = "";
  claimResponse.clear();
  if (!signedIn) {
    Serial.println("Pairing failed: Firebase authentication did not complete.");
    sendBleFailure("credential-exchange-failed");
    blePairingBusy = false;
    return;
  }
  if (!persistPairing(assignedHouse, controllerId, newRefreshToken, generation)) {
    Serial.println("Pairing failed: identity metadata could not be saved.");
    sendBleFailure("credential-persistence-failed");
    Serial.println("Pairing was not reported successful: secure identity persistence failed.");
    blePairingBusy = false;
    return;
  }
  if (PROTECTED_NVS_AVAILABLE) preferences.remove("pair_recover");
  pendingRecoverySecret = "";
  volatilePairingToken = "";
  firebaseIdToken = newIdToken;
  idTokenExpiresAtMs = millis() + static_cast<uint32_t>(lifetime) * 1000UL;
  firebaseSessionAuthenticated = true;
  pairingReadinessPending = true;
  if (!reportControllerReadiness()) {
    sendBleFailure("cloud-readiness-pending");
    Serial.println("Pairing state is stored; cloud readiness will be retried over HTTPS.");
    blePairingBusy = false;
    return;
  }
  sendBlePairingSuccess(houseId, controllerId);
  Serial.println("Pairing succeeded; authenticated session is active.");
  if (mqttClient.connected()) mqttClient.disconnect();
  blePairingBusy = false;
}

void retryPendingUnpairAcknowledgement() {
  if (unpairPhase.isEmpty() || unpairPhase == "invalid" ||
      static_cast<int32_t>(millis() - nextAckAttemptMs) < 0) return;
  nextAckAttemptMs = millis() + 5000;
  if (unpairPhase == "prepared") acknowledgeUnpair(false);
  else if (unpairPhase == "commit") acknowledgeUnpair(true);
}

void drainUnpairMessages() {
  if (unpairMessageQueue == nullptr) return;
  UnpairMessage message = {};
  while (xQueueReceive(unpairMessageQueue, &message, 0) == pdTRUE) {
    receiveUnpairControl(reinterpret_cast<const byte*>(message.payload),
                         strnlen(message.payload, sizeof(message.payload)));
    memset(message.payload, 0, sizeof(message.payload));
  }
}

void pollControllerOperations() {
  if (!PROTECTED_NVS_AVAILABLE || !NVS_ENCRYPTION_AVAILABLE ||
      !preferencesReady || houseId.isEmpty() || controllerId.isEmpty() ||
      unpairPhase == "invalid" ||
      static_cast<int32_t>(millis() - nextControllerPollMs) < 0) return;
  nextControllerPollMs = millis() + CONTROLLER_POLL_INTERVAL_MS;
  if (!refreshFirebaseIdToken()) {
    Serial.println("Controller operation poll deferred: Firebase authentication unavailable.");
    return;
  }

  StaticJsonDocument<160> request;
  request["controllerId"] = controllerId;
  DynamicJsonDocument response(1024);
  if (!workerPost(WORKER_OPERATION_POLL_PATH, request, firebaseIdToken, response)) {
    Serial.println("Controller operation poll failed; it will retry.");
    return;
  }
  JsonObject localControl = response["localControl"].as<JsonObject>();
  if (!localControl.isNull() && localControl["status"].is<const char*>() &&
      localControl["localGeneration"].is<int>()) {
    applyLocalControlPolicy(localControl["status"].as<String>(),
                            localControl["localGeneration"].as<int>(),
                            localControl["minIssuedAt"].is<int64_t>()
                                ? localControl["minIssuedAt"].as<int64_t>() : 0);
  }
  if (response["operation"].isNull()) return;
  JsonObject operation = response["operation"].as<JsonObject>();
  if (operation.isNull() || operation["v"] != 1 || operation["type"] != "unpair" ||
      !operation["phase"].is<const char*>() ||
      !operation["operationId"].is<const char*>() ||
      !operation["houseId"].is<const char*>() ||
      !operation["controllerId"].is<const char*>() ||
      !operation["expiresAt"].is<const char*>()) {
    Serial.println("Worker operation response was invalid; ignored.");
    return;
  }

  char payload[384] = {};
  const size_t length = serializeJson(operation, payload, sizeof(payload));
  if (length == 0 || length >= sizeof(payload)) {
    Serial.println("Worker operation response exceeded the supported size.");
    return;
  }
  receiveUnpairControl(reinterpret_cast<const byte*>(payload), length);
  memset(payload, 0, sizeof(payload));
}


// ---------- Add ESP-NOW Peers ----------

// Forward declaration for the ESP-NOW receive callback registered below.
void OnDataRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len);

uint8_t nodeIndexForMac(const uint8_t* mac) {
  if (mac == nullptr) return 0;
  if (memcmp(mac, NODE1_MAC, 6) == 0) return 1;
  if (memcmp(mac, NODE2_MAC, 6) == 0) return 2;
  return 0;
}

// Runs in the Wi-Fi task: only queue the MAC-layer delivery result.
void OnDataSent(const uint8_t* mac, esp_now_send_status_t status) {
  const uint8_t node = nodeIndexForMac(mac);
  if (node == 0 || nodeFrameQueue == nullptr) return;
  NodeFrameMessage frame = {};
  frame.node = node;
  frame.kind = NODE_FRAME_TX;
  frame.length = 1;
  frame.payload[0] = status == ESP_NOW_SEND_SUCCESS ? 1 : 0;
  xQueueSend(nodeFrameQueue, &frame, 0);
}

// Queues a Node frame (without its prefix) for processing in loop().
void queueNodeFrame(uint8_t node, uint8_t kind, const uint8_t* data, size_t length) {
  if (nodeFrameQueue == nullptr || length == 0) return;
  NodeFrameMessage frame = {};
  if (length >= sizeof(frame.payload)) return;
  frame.node = node;
  frame.kind = kind;
  frame.length = static_cast<uint8_t>(length);
  memcpy(frame.payload, data, length);
  if (xQueueSend(nodeFrameQueue, &frame, 0) != pdTRUE) {
    Serial.println("Node frame queue full; frame dropped.");
  }
}

void setupESPNow() {

  if (espNowReady) return;

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization FAILED!");
    return;
  }

  esp_now_peer_info_t peerInfo = {};

  peerInfo.channel = 0;
  peerInfo.encrypt = false;

  // Add Node 1
  memcpy(peerInfo.peer_addr, NODE1_MAC, 6);

  if (esp_now_add_peer(&peerInfo) == ESP_OK) {
    Serial.println("NODE 1 added successfully!");
  } else {
    Serial.println("NODE 1 add failed!");
  }

  // Add Node 2
  memcpy(peerInfo.peer_addr, NODE2_MAC, 6);

  if (esp_now_add_peer(&peerInfo) == ESP_OK) {
    Serial.println("NODE 2 added successfully!");
  } else {
    Serial.println("NODE 2 add failed!");
  }

  // Register ESP-NOW receiver and MAC-layer delivery callback
  esp_now_register_recv_cb(OnDataRecv);
  esp_now_register_send_cb(OnDataSent);

  espNowReady = true;
  Serial.println("ESP-NOW READY!");
}


// ---------- ESP-NOW Receive Callback ----------

void OnDataRecv(
  const esp_now_recv_info_t *info,
  const uint8_t *data,
  int len
) {

  const uint8_t node = nodeIndexForMac(info != nullptr ? info->src_addr : nullptr);
  if (node == 0 || data == nullptr || len <= 0) {
    Serial.println("ESP-NOW: Unknown sender ignored!");
    return;
  }

  // Relay acknowledgement from either configured Node (see docs/NODE_ESPNOW_PROTOCOL.md).
  const size_t ackPrefixLength = strlen(smartassist::kNodeAckPrefix);
  if (static_cast<size_t>(len) > ackPrefixLength &&
      memcmp(data, smartassist::kNodeAckPrefix, ackPrefixLength) == 0) {
    queueNodeFrame(node, NODE_FRAME_ACK, data + ackPrefixLength, len - ackPrefixLength);
    return;
  }

  // Only accept PIR events from Node 2
  if (node != 2) {
    Serial.println("ESP-NOW: Unexpected frame from Node 1 ignored.");
    return;
  }

  const char* prefix = smartassist::kNodePirPrefix;
  const size_t prefixLength = strlen(prefix);

  // Check message length
  if (len <= prefixLength) {
    return;
  }

  // Identify PIR event message
  if (memcmp(data, prefix, prefixLength) != 0) {
    return;
  }

  Serial.println("\n========== PIR EVENT RECEIVED ==========");

  PirEventMessage eventMessage = {};

  size_t payloadLength = len - prefixLength;

  if (payloadLength >= sizeof(eventMessage.payload)) {
    Serial.println("PIR event payload too large!");
    return;
  }

  // Remove PIR_EVENT: prefix
  memcpy(
    eventMessage.payload,
    data + prefixLength,
    payloadLength
  );

  eventMessage.payload[payloadLength] = '\0';

  Serial.print("Event JSON: ");
  Serial.println(eventMessage.payload);

  // Also report the PIR-driven light state to the Worker (independent of MQTT).
  queueNodeFrame(node, NODE_FRAME_PIR, data + prefixLength, payloadLength);

  // Queue event for MQTT publishing in loop()
  if (pirEventQueue != nullptr) {

    if (xQueueSend(pirEventQueue, &eventMessage, 0) == pdTRUE) {
      Serial.println("PIR event added to queue!");
    } else {
      Serial.println("PIR event queue FULL! Event dropped.");
    }

  } else {

    Serial.println("PIR event queue unavailable!");

  }

  Serial.println("========================================");
}


// ---------- Process PIR Events ----------

void processPirEvents() {
  if (pirEventQueue == nullptr || !mqttClient.connected() || houseId.isEmpty() ||
      !unpairPhase.isEmpty()) return;
  PirEventMessage eventMessage = {};
  if (xQueueReceive(pirEventQueue, &eventMessage, 0) != pdTRUE) return;
  if (static_cast<int32_t>(millis() - eventMessage.retryAtMs) < 0) {
    xQueueSend(pirEventQueue, &eventMessage, 0);
    return;
  }
  if (mqttClient.publish(pirEventTopic.c_str(), eventMessage.payload)) {
    Serial.println("PIR event forwarded to the House event topic.");
    return;
  }
  if (eventMessage.attempts >= 5) {
    Serial.println("PIR event dropped after bounded MQTT retries.");
    return;
  }
  eventMessage.attempts++;
  const uint8_t shift = eventMessage.attempts > 4 ? 4 : eventMessage.attempts;
  const uint32_t backoff = 500UL << shift;
  eventMessage.retryAtMs = millis() + backoff;
  if (xQueueSend(pirEventQueue, &eventMessage, 0) != pdTRUE) {
    Serial.println("PIR retry queue full; event dropped.");
  }
}


// ---------- Forward MQTT Command ----------

// Remote commands use dispatchRemoteCommand(): the shared CommandEngine
// re-encodes the original Node JSON {cmdId, channel, state}, de-duplicates by
// command ID, and correlates the Node "ACK:" frame (see local_control_engine.hpp).

bool isValidRoomCommandPayload(byte* payload, unsigned int length) {
  if (payload == nullptr || length == 0 || length > 250) return false;
  StaticJsonDocument<192> request;
  const DeserializationError error = deserializeJson(request, payload, length);
  if (error || !request["channel"].is<int>() ||
      !request["state"].is<const char*>()) return false;
  const int channel = request["channel"].as<int>();
  const String state = request["state"].as<String>();
  const String commandId = request["cmdId"].as<String>();
  return channel >= 0 && channel <= 2 && (state == "ON" || state == "OFF") &&
      request["cmdId"].is<const char*>() && validOperationId(commandId);
}


// ---------- MQTT Callback ----------

void mqttCallback(
  char* topic,
  byte* payload,
  unsigned int length
) {
  if (topic == nullptr || payload == nullptr) return;
  if (controllerControlTopic.length() > 0 &&
      controllerControlTopic.equals(topic)) {
    if (unpairMessageQueue == nullptr || length == 0 || length >= 384) return;
    UnpairMessage message = {};
    memcpy(message.payload, payload, length);
    message.payload[length] = '\0';
    if (xQueueSend(unpairMessageQueue, &message, 0) != pdTRUE) {
      Serial.println("Controller control queue full; message deferred to backend retry.");
    }
    return;
  }

  // Once unpair preparation is durable, stop applying House-scoped commands.
  if (houseId.isEmpty() || !unpairPhase.isEmpty()) return;

  const String room1Topic = "smartassist/" + houseId + "/ROOM1_NODE/cmd";
  const String room2Topic = "smartassist/" + houseId + "/ROOM2_NODE/cmd";
  if (!isValidRoomCommandPayload(payload, length)) {
    Serial.println("MQTT room command rejected: invalid payload.");
    return;
  }
  if (room1Topic.equals(topic)) {
    Serial.println("MQTT Room 1 command received.");
    dispatchRemoteCommand("ROOM1_NODE", payload, length);
  }

  else if (room2Topic.equals(topic)) {
    Serial.println("MQTT Room 2 command received.");
    dispatchRemoteCommand("ROOM2_NODE", payload, length);
  }

  else Serial.println("MQTT room command rejected: topic is not assigned to this House.");
}

// ---------- SoftAP provisioning ----------

String newProvisioningNonce() {
  char value[49];
  for (size_t i = 0; i < 24; ++i) {
    snprintf(value + (i * 2), 3, "%02x", static_cast<unsigned>(esp_random() & 0xff));
  }
  value[48] = '\0';
  return String(value);
}

void processFactorySetupSecret() {
  if (!PROTECTED_NVS_AVAILABLE || !preferencesReady || !setupPassword.isEmpty() ||
      !provisionedWifiSsid.isEmpty() || Serial.available() <= 0) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  const String prefix = "FACTORY_SETUP_SECRET:";
  if (!line.startsWith(prefix)) return;
  const String candidate = line.substring(prefix.length());
  bool valid = candidate.length() == 43;
  for (size_t i = 0; valid && i < candidate.length(); ++i) {
    const char c = candidate[i];
    valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '_' || c == '-';
  }
  if (!valid) {
    Serial.println("Factory setup secret rejected.");
    return;
  }
  if (preferences.putString("setup_pass", candidate) != candidate.length()) {
    Serial.println("Factory setup secret storage failed.");
    return;
  }
  setupPassword = candidate;
  Serial.println("Factory setup secret enrolled in protected storage.");
}

bool constantTimeEquals(const String& left, const String& right) {
  if (left.length() != right.length()) return false;
  uint8_t difference = 0;
  for (size_t i = 0; i < left.length(); ++i) {
    difference |= static_cast<uint8_t>(left[i]) ^ static_cast<uint8_t>(right[i]);
  }
  return difference == 0;
}

String setupChallengeProof(const String& challenge) {
  const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (info == nullptr) return "";
  const String message = "SmartAssist-Setup-v1:" + challenge;
  uint8_t digest[32] = {};
  if (mbedtls_md_hmac(info,
                      reinterpret_cast<const unsigned char*>(setupPassword.c_str()),
                      setupPassword.length(),
                      reinterpret_cast<const unsigned char*>(message.c_str()),
                      message.length(), digest) != 0) return "";
  char encoded[65] = {};
  for (size_t i = 0; i < sizeof(digest); ++i) {
    snprintf(encoded + (i * 2), 3, "%02x", digest[i]);
  }
  memset(digest, 0, sizeof(digest));
  return String(encoded);
}

bool validProvisioningSession() {
  if (provisioningNonce.isEmpty() || provisioningNonceUsed ||
      static_cast<int32_t>(provisioningNonceExpiresAt - millis()) <= 0) return false;
  return constantTimeEquals(provisioningServer.header("X-Setup-Session"), provisioningNonce);
}

void provisioningStatus(bool includePrivate = false) {
  StaticJsonDocument<512> response;
  response["version"] = 1;
  response["controllerId"] = deriveControllerId();
  response["ssid"] = provisioningSsid;
  response["phase"] = provisioningPhase;
  response["wifiConnected"] = WiFi.status() == WL_CONNECTED;
  response["backendRegistered"] = cloudPairingReady;
  response["mqttConnected"] = mqttClient.connected();
  if (!provisioningError.isEmpty()) response["error"] = provisioningError;
  if (includePrivate && validProvisioningSession()) {
    response["houseId"] = houseId;
  }
  String body;
  serializeJson(response, body);
  provisioningServer.send(200, "application/json", body);
}

void startProvisioningServer() {
  if (provisioningServerStarted) return;
  if (provisioningRetryAt != 0 &&
      static_cast<int32_t>(millis() - provisioningRetryAt) < 0) return;
  provisioningRetryAt = 0;
  if (setupPassword.length() < 12 || !PROTECTED_NVS_AVAILABLE ||
      !NVS_ENCRYPTION_AVAILABLE) {
    if (provisioningPhase != "setup_secret_missing") {
      Serial.println("Provisioning disabled: unique setup secret or encrypted NVS is unavailable.");
    }
    provisioningPhase = "setup_secret_missing";
    return;
  }
  const String mac = WiFi.macAddress();
  String suffix;
  for (int i = max(0, static_cast<int>(mac.length()) - 8); i < mac.length(); ++i) {
    if (mac[i] != ':') suffix += static_cast<char>(toupper(mac[i]));
  }
  provisioningSsid = "SmartAssist-" + suffix;
  WiFi.mode(WIFI_AP_STA);
  if (!WiFi.softAP(provisioningSsid.c_str(), setupPassword.c_str())) {
    Serial.println("Provisioning AP failed to start.");
    return;
  }
  const char* sessionHeaders[] = {"X-Setup-Session"};
  provisioningServer.collectHeaders(sessionHeaders, 1);
  provisioningServer.on("/v1/status", HTTP_GET, []() {
    if (!validProvisioningSession()) {
      provisioningStatus(false);  // Read-only status is intentionally public on WPA2 AP.
      return;
    }
    provisioningStatus(true);
  });
  provisioningServer.on("/v1/challenge", HTTP_GET, []() {
    if (static_cast<int32_t>(millis() - provisioningLockoutUntil) < 0) {
      provisioningServer.send(429, "application/json", "{\"error\":\"locked\"}");
      return;
    }
    provisioningChallenge = newProvisioningNonce();
    provisioningChallengeExpiresAt = millis() + 60000UL;
    provisioningChallengeUsed = false;
    StaticJsonDocument<192> response;
    response["version"] = 1;
    response["challenge"] = provisioningChallenge;
    response["expiresInSeconds"] = 60;
    String body;
    serializeJson(response, body);
    provisioningServer.send(200, "application/json", body);
  });
  provisioningServer.on("/v1/session", HTTP_POST, []() {
    if (static_cast<int32_t>(millis() - provisioningLockoutUntil) < 0) {
      provisioningServer.send(429, "application/json", "{\"error\":\"locked\"}");
      return;
    }
    if (!provisioningServer.hasArg("plain") || provisioningServer.arg("plain").length() > 512) {
      provisioningServer.send(413, "application/json", "{\"error\":\"invalid_request\"}");
      return;
    }
    StaticJsonDocument<512> request;
    if (deserializeJson(request, provisioningServer.arg("plain")) || request["version"] != 1 ||
        !request["challenge"].is<const char*>() || !request["proof"].is<const char*>()) {
      provisioningServer.send(400, "application/json", "{\"error\":\"invalid_request\"}");
      return;
    }
    const String suppliedChallenge = request["challenge"].as<String>();
    const String suppliedProof = request["proof"].as<String>();
    const bool challengeValid = !provisioningChallengeUsed &&
        static_cast<int32_t>(provisioningChallengeExpiresAt - millis()) > 0 &&
        constantTimeEquals(suppliedChallenge, provisioningChallenge);
    provisioningChallengeUsed = true;
    const String expectedProof = challengeValid ? setupChallengeProof(suppliedChallenge) : "";
    if (expectedProof.isEmpty() || !constantTimeEquals(suppliedProof, expectedProof)) {
      if (++provisioningAuthFailures >= 5) {
        provisioningAuthFailures = 0;
        provisioningLockoutUntil = millis() + 60000;
      }
      provisioningServer.send(401, "application/json", "{\"error\":\"unauthorized\"}");
      return;
    }
    provisioningAuthFailures = 0;
    provisioningChallenge = "";
    provisioningNonce = newProvisioningNonce();
    provisioningNonceExpiresAt = millis() + 5UL * 60UL * 1000UL;
    provisioningNonceUsed = false;
    StaticJsonDocument<256> response;
    response["version"] = 1;
    response["session"] = provisioningNonce;
    response["expiresInSeconds"] = 300;
    String body;
    serializeJson(response, body);
    provisioningServer.send(200, "application/json", body);
  });
  provisioningServer.on("/v1/config", HTTP_POST, []() {
    if (!validProvisioningSession()) {
      provisioningServer.send(401, "application/json", "{\"error\":\"session_expired\"}");
      return;
    }
    if (!provisioningServer.hasArg("plain") || provisioningServer.arg("plain").length() > 1536) {
      provisioningServer.send(413, "application/json", "{\"error\":\"invalid_request\"}");
      return;
    }
    StaticJsonDocument<1536> request;
    if (deserializeJson(request, provisioningServer.arg("plain")) || request["version"] != 1 ||
        !request["ssid"].is<const char*>() || !request["password"].is<const char*>() ||
        !request["pairingToken"].is<const char*>()) {
      provisioningServer.send(400, "application/json", "{\"error\":\"invalid_request\"}");
      return;
    }
    const String ssid = request["ssid"].as<String>();
    const String password = request["password"].as<String>();
    const String token = request["pairingToken"].as<String>();
    if (ssid.isEmpty() || ssid.length() > 32 || password.length() > 63 ||
        (houseId.isEmpty() && !validPairingToken(token)) ||
        provisioningPhase == "connecting_wifi" || provisioningPhase == "claiming") {
      provisioningServer.send(400, "application/json", "{\"error\":\"invalid_configuration\"}");
      return;
    }
    provisioningNonceUsed = true;
    provisioningPairingToken = token;
    provisioningPhase = "connecting_wifi";
    provisioningError = "";
    if (preferences.putString("wifi_next_ssid", ssid) != ssid.length() ||
        preferences.putString("wifi_next_pass", password) != password.length()) {
      provisioningPairingToken = "";
      provisioningPhase = "failed";
      provisioningError = "storage_unavailable";
      provisioningServer.send(503, "application/json", "{\"error\":\"storage_unavailable\"}");
      return;
    }
    provisionedWifiSsid = ssid;
    provisionedWifiPassword = password;
    provisioningWifiCandidate = true;
    wifiProvisioningStartedAt = millis();
    wifiStarted = false;
    nextWifiAttemptMs = 0;
    WiFi.disconnect(false, false);
    provisioningServer.send(202, "application/json", "{\"version\":1,\"phase\":\"connecting_wifi\"}");
  });
  provisioningServer.on("/v1/reset", HTTP_POST, []() {
    if (!validProvisioningSession()) {
      provisioningServer.send(401, "application/json", "{\"error\":\"session_expired\"}");
      return;
    }
    provisioningNonceUsed = true;
    preferences.remove("wifi_next_ssid");
    preferences.remove("wifi_next_pass");
    preferences.remove("wifi_ssid");
    preferences.remove("wifi_pass");
    provisionedWifiSsid = "";
    provisionedWifiPassword = "";
    provisioningPairingToken = "";
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_AP_STA);
    provisioningPhase = "waiting_for_wifi";
    provisioningError = "";
    wifiStarted = false;
    provisioningServer.send(200, "application/json", "{\"version\":1,\"phase\":\"waiting_for_wifi\"}");
  });
  provisioningServer.begin();
  provisioningServerStarted = true;
  provisioningStartedAt = millis();
  Serial.printf("Protected provisioning AP started: %s\n", provisioningSsid.c_str());
}

void stopProvisioningServer() {
  if (!provisioningServerStarted) return;
  provisioningServer.stop();
  WiFi.softAPdisconnect(true);
  provisioningServerStarted = false;
  provisioningNonce = "";
  provisioningPairingToken = "";
  if (WiFi.status() == WL_CONNECTED) WiFi.mode(WIFI_STA);
  Serial.println("Temporary provisioning AP stopped.");
}

void handleProvisioning() {
#if defined(CONFIG_SMARTASSIST_REPROVISION_GPIO) && CONFIG_SMARTASSIST_REPROVISION_GPIO >= 0
  if (!provisioningServerStarted) {
    if (digitalRead(CONFIG_SMARTASSIST_REPROVISION_GPIO) == LOW) {
      if (reprovisionButtonPressedAt == 0) reprovisionButtonPressedAt = millis();
      if (!reprovisionButtonTriggered &&
          static_cast<uint32_t>(millis() - reprovisionButtonPressedAt) >= 5000) {
        reprovisionButtonTriggered = true;
        provisioningPhase = "waiting_for_wifi";
        provisioningError = "";
        startProvisioningServer();
      }
    } else {
      reprovisionButtonPressedAt = 0;
      reprovisionButtonTriggered = false;
    }
  }
#endif
  if (provisioningServerStarted) {
    provisioningServer.handleClient();
    if (provisioningPhase == "complete" &&
        provisioningCompletedAt != 0 &&
        static_cast<uint32_t>(millis() - provisioningCompletedAt) > 30000) {
      stopProvisioningServer();
    } else if (static_cast<uint32_t>(millis() - provisioningStartedAt) >
                   20UL * 60UL * 1000UL &&
               provisioningPhase != "complete") {
      provisioningRetryAt = millis() + 60000;
      stopProvisioningServer();
    }
  }
}

// ---------- WiFi Connection ----------

void connectWiFi() {
  static bool configured = false;
  static bool previouslyConnected = false;
  if (!configured) {
    WiFi.mode(provisioningServerStarted ? WIFI_AP_STA : WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    configured = true;
  }
  if (WiFi.status() == WL_CONNECTED) {
    if (!previouslyConnected) {
      Serial.println("WiFi connected.");
      Serial.println(WiFi.localIP());
      Serial.printf("WiFi channel: %d\n", (int)WiFi.channel());
      previouslyConnected = true;
      if (preferencesReady && provisioningWifiCandidate && !provisionedWifiSsid.isEmpty() &&
          preferences.getString("wifi_next_ssid", "").length() > 0) {
        preferences.putString("wifi_ssid", provisionedWifiSsid);
        preferences.putString("wifi_pass", provisionedWifiPassword);
        preferences.remove("wifi_next_ssid");
        preferences.remove("wifi_next_pass");
          provisioningPhase = houseId.isEmpty()
              ? "claiming"
              : (mqttClient.connected() ? "complete" : "connecting_mqtt");
          if (provisioningPhase == "complete") provisioningCompletedAt = millis();
        provisioningWifiCandidate = false;
      }
      if (!provisioningPairingToken.isEmpty() && pairingRequestQueue != nullptr) {
        PairingRequestMessage message{};
        provisioningPairingToken.toCharArray(message.token, sizeof(message.token));
        if (xQueueSend(pairingRequestQueue, &message, 0) == pdTRUE) {
          provisioningClaimQueued = true;
          provisioningPairingToken = "";
        }
      }
      configTime(0, 0, "pool.ntp.org", "time.google.com");
      // ESP-NOW peers use channel 0, i.e. the station's current AP channel.
    }
    return;
  }
  previouslyConnected = false;
  if (provisioningWifiCandidate &&
      static_cast<uint32_t>(millis() - wifiProvisioningStartedAt) > 45000) {
    preferences.remove("wifi_next_ssid");
    preferences.remove("wifi_next_pass");
    provisionedWifiSsid = preferences.getString("wifi_ssid", "");
    provisionedWifiPassword = preferences.getString("wifi_pass", "");
    provisioningPairingToken = "";
    provisioningWifiCandidate = false;
    provisioningPhase = "failed";
    provisioningError = "wifi_connection_failed";
    wifiStarted = false;
    nextWifiAttemptMs = millis() + 10000;
  }
  if (!wifiStarted || static_cast<int32_t>(millis() - nextWifiAttemptMs) >= 0) {
    if (provisionedWifiSsid.isEmpty()) {
      provisioningPhase = "waiting_for_wifi";
      startProvisioningServer();
      return;
    }
    WiFi.begin(provisionedWifiSsid.c_str(), provisionedWifiPassword.c_str());
    wifiStarted = true;
    nextWifiAttemptMs = millis() + 10000;
    Serial.println("WiFi connection attempt started.");
  }
}


// ---------- MQTT Connection ----------

void connectMQTT() {
#if CONFIG_SMARTASSIST_DEVELOPMENT_MODE
  if (!firebaseSessionAuthenticated) return;
#endif
  if (mqttUsername.isEmpty() || mqttPassword.isEmpty() ||
      mqttCredentialGeneration != credentialGeneration) {
    static bool missingCredentialsReported = false;
    if (!missingCredentialsReported) {
      Serial.println("MQTT unavailable: protected per-controller credentials are not provisioned.");
      missingCredentialsReported = true;
    }
    return;
  }
  if (WiFi.status() != WL_CONNECTED || mqttClient.connected() ||
      static_cast<int32_t>(millis() - nextMqttAttemptMs) < 0) return;
  nextMqttAttemptMs = millis() + 5000;
  String clientId = "SmartAssist-Main-";
  clientId += WiFi.macAddress();
  if (!mqttClient.connect(clientId.c_str(), mqttUsername.c_str(), mqttPassword.c_str())) {
    Serial.printf("MQTT connection attempt failed (%d).\n", mqttClient.state());
    return;
  }
  Serial.println("MQTT connected over verified TLS.");
  if (cloudPairingReady && provisioningServerStarted) {
    provisioningPhase = "complete";
    provisioningCompletedAt = millis();
    provisioningError = "";
  }

  const String activeHouse = houseId;
  const String topicHouse = !activeHouse.isEmpty() ? activeHouse : pendingUnpairHouseId;
  commandTopic = activeHouse.isEmpty()
      ? ""
      : "smartassist/" + activeHouse + "/+/cmd";
  pirEventTopic = activeHouse.isEmpty()
      ? ""
      : "smartassist/" + activeHouse + "/ROOM2_NODE/events";
  controllerControlTopic = topicHouse.isEmpty() || controllerId.isEmpty()
      ? ""
      : "smartassist/" + topicHouse + "/controllers/" + controllerId + "/control";

  if (!commandTopic.isEmpty() && unpairPhase.isEmpty()) {
    if (mqttClient.subscribe(commandTopic.c_str())) {
      Serial.println("Existing room command subscription restored.");
    }
  }
  if (!controllerControlTopic.isEmpty()) {
    if (mqttClient.subscribe(controllerControlTopic.c_str())) {
      Serial.println("Controller control subscription restored.");
    }
  }
  if (!activeHouse.isEmpty() && unpairPhase.isEmpty()) {
    mqttClient.publish(("smartassist/" + activeHouse + "/MAIN_01/status").c_str(), "ONLINE");
    Serial.println("PIR event topic configured for ROOM2_NODE.");
  }
}


// ---------- Setup ----------

void setup() {

  Serial.begin(115200);
  setenv("TZ", "UTC0", 1);
  tzset();
  pirEventQueue = xQueueCreate(10, sizeof(PirEventMessage));
  pairingRequestQueue = xQueueCreate(2, sizeof(PairingRequestMessage));
  unpairMessageQueue = xQueueCreate(4, sizeof(UnpairMessage));
  nodeFrameQueue = xQueueCreate(12, sizeof(NodeFrameMessage));
  if (pirEventQueue == nullptr || pairingRequestQueue == nullptr ||
      unpairMessageQueue == nullptr || nodeFrameQueue == nullptr) {
    Serial.println("Required event queue creation failed; pairing/control disabled.");
  }

  loadPersistentIdentity();
  loadLocalControlState();
#if defined(CONFIG_SMARTASSIST_REPROVISION_GPIO) && CONFIG_SMARTASSIST_REPROVISION_GPIO >= 0
  if (CONFIG_SMARTASSIST_REPROVISION_GPIO < 34) {
    pinMode(CONFIG_SMARTASSIST_REPROVISION_GPIO, INPUT_PULLUP);
  } else {
    pinMode(CONFIG_SMARTASSIST_REPROVISION_GPIO, INPUT);
  }
#endif
  connectWiFi();
  startPairingBle();

  // Preserve the existing EMQX CA validation; Firebase uses its own GTS root.
  secureClient.setCACert(ca_cert);
  secureClient.setTimeout(8000);
  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  mqttClient.setBufferSize(512);
  mqttClient.setSocketTimeout(5);
  nextAckAttemptMs = millis() + 5000;
  connectWiFi();
  connectMQTT();
}


// ---------- Main Loop ----------

void loop() {
  processFactorySetupSecret();
  handleProvisioning();
  connectWiFi();
  if (WiFi.status() == WL_CONNECTED) {
    if (!espNowReady) setupESPNow();
    retryMqttCredentialProvisioning();
    connectMQTT();
  }
  mqttClient.loop();
  processNodeFrames();
  serviceLocalControl();
  drainUnpairMessages();
  processPairingRequests();
  retryControllerReadiness();
  pollControllerOperations();
  retryLocalCredentialProvisioning();
  retryPendingUnpairAcknowledgement();
  processPirEvents();
  flushCommandReports();
}
