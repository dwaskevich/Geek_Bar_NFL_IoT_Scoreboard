#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>
#include <ArduinoJson.h>
#include <ESP8266WiFiMulti.h>

ESP8266WiFiMulti wifiMulti;

const char* ESPN_URL     = "https://site.api.espn.com/apis/site/v2/sports/football/nfl/scoreboard";
const char* TARGET_TEAM  = "GB"; // Green Bay Packers

const unsigned long POLL_INTERVAL_MS = 30000; // Poll ESPN every 30 seconds
unsigned long lastPoll = 0;

// 12-Byte UART Packet Structure
struct __attribute__((packed)) ScorePacket {
  uint8_t sync1 = 0xAA;
  uint8_t sync2 = 0x55;
  uint8_t state = 0;       // 0=None, 1=Pre, 2=Live, 3=Final
  uint8_t gbScore = 0;
  uint8_t oppScore = 0;
  uint8_t period = 0;
  char    oppAbbr[3] = {'-', '-', '-'};
  uint8_t ledMode = 0;     // 0=Idle, 1=Green(Win), 2=Yellow(Tie), 3=Red(Lose)
  uint8_t flags = 0;       // Bit 0: GB Home, Bit 1: Error, Bits 2-3: GB TO, Bits 4-5: Opp TO
  uint8_t checksum = 0;
};

void sendPacket(ScorePacket& pkt) {
  uint8_t* raw = (uint8_t*)&pkt;
  uint8_t xsum = 0;
  for (int i = 2; i <= 10; i++) {
    xsum ^= raw[i];
  }
  pkt.checksum = xsum;
  Serial.write(raw, sizeof(ScorePacket));
}

void fetchAndSendScore() {
  ScorePacket pkt;

  if (WiFi.status() != WL_CONNECTED) {
    pkt.flags |= (1 << 1); // Set error bit
    sendPacket(pkt);
    return;
  }

  std::unique_ptr<BearSSL::WiFiClientSecure> client(new BearSSL::WiFiClientSecure);
  client->setInsecure(); // Skip root CA verification to save ~15KB RAM
  client->setBufferSizes(16384, 512); // Full 16KB TLS RX record buffer, tiny 512B TX buffer

  HTTPClient https;
  https.useHTTP10(true); // Disables chunked encoding for clean ArduinoJson streaming
  https.setTimeout(15000); // Give plenty of time for 276KB over TLS

  if (https.begin(*client, ESPN_URL)) {
    https.addHeader("Accept-Encoding", "identity"); // MUST be after begin()!
    https.setUserAgent("ESP8266");
    int httpCode = https.GET();

    if (httpCode == HTTP_CODE_OK) {
      // 1. Filter to keep ONLY Packers game fields & live timeouts
      JsonDocument filter;
      JsonObject eventFilter = filter["events"].add<JsonObject>();
      eventFilter["shortName"] = true;
      eventFilter["status"]["period"] = true;
      eventFilter["status"]["type"]["state"] = true;

      JsonObject compFilter = eventFilter["competitions"].add<JsonObject>();
      compFilter["situation"]["homeTimeouts"] = true;
      compFilter["situation"]["awayTimeouts"] = true;
      compFilter["situation"]["possession"]   = true;

      JsonObject competitorFilter = compFilter["competitors"].add<JsonObject>();
      competitorFilter["homeAway"] = true;
      competitorFilter["score"] = true;
      competitorFilter["team"]["abbreviation"] = true;

      // 2. Deserialize directly from HTTP stream
      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, https.getStream(), DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(16));

      if (!err) {
        for (JsonObject event : doc["events"].as<JsonArray>()) {
          const char* shortName = event["shortName"] | "";

          if (strstr(shortName, TARGET_TEAM) != nullptr) {
            const char* stateStr = event["status"]["type"]["state"] | "pre";
            if (strcmp(stateStr, "pre") == 0)       pkt.state = 1;
            else if (strcmp(stateStr, "in") == 0)   pkt.state = 2;
            else if (strcmp(stateStr, "post") == 0) pkt.state = 3;

            pkt.period = event["status"]["period"] | 0;

            JsonObject comp = event["competitions"][0];
            bool gbIsHome = false;

            for (JsonObject teamObj : comp["competitors"].as<JsonArray>()) {
              const char* abbr = teamObj["team"]["abbreviation"] | "---";
              uint8_t score = atoi(teamObj["score"] | "0");
              const char* homeAway = teamObj["homeAway"] | "away";

              if (strcmp(abbr, TARGET_TEAM) == 0) {
                pkt.gbScore = score;
                if (strcmp(homeAway, "home") == 0) {
                  gbIsHome = true;
                  pkt.flags |= (1 << 0);
                }
              } else {
                pkt.oppScore = score;
                memset(pkt.oppAbbr, ' ', 3);
                size_t len = strlen(abbr);
                memcpy(pkt.oppAbbr, abbr, len > 3 ? 3 : len);
              }
            }

            // Extract Timeouts (only populated by ESPN during live games)
            uint8_t gbTimeouts  = 0;
            uint8_t oppTimeouts = 0;

            // Extract Possession (0 = None/Unknown, 1 = GB, 2 = Opponent ... only populated by ESPN during live games)
            uint8_t possession = 0;

            if (pkt.state == 1) {
              gbTimeouts = 3;
              oppTimeouts = 3;
            } else if (pkt.state == 2 && !comp["situation"].isNull()) {
              uint8_t homeTO = comp["situation"]["homeTimeouts"] | 3;
              uint8_t awayTO = comp["situation"]["awayTimeouts"] | 3;
              gbTimeouts  = gbIsHome ? homeTO : awayTO;
              oppTimeouts = gbIsHome ? awayTO : homeTO;
              const char* possId = comp["situation"]["possession"] | "";
              if (strlen(possId) > 0) {
                // Green Bay Packers ESPN Team ID is "9" (or compare against saved gbTeamId)
                possession = (strcmp(possId, "9") == 0) ? 1 : 2;
              }
            }

            pkt.flags |= ((gbTimeouts & 0x03) << 2);
            pkt.flags |= ((oppTimeouts & 0x03) << 4);
            pkt.flags |= ((possession & 0x03) << 6);

            // Compute LED color state
            if (pkt.state >= 2) {
              if (pkt.gbScore > pkt.oppScore)      pkt.ledMode = 1; // Green
              else if (pkt.gbScore == pkt.oppScore) pkt.ledMode = 2; // Yellow
              else                                  pkt.ledMode = 3; // Red
            } else {
              pkt.ledMode = 0;
            }
            break;
          }
        }
      } else {
        pkt.flags |= (1 << 1); // JSON parse error
      }
    } else {
      pkt.flags |= (1 << 1); // HTTP error
    }
    https.end();
  } else {
    pkt.flags |= (1 << 1); // Connection error
  }

  sendPacket(pkt);
}

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);

  // Register your Wi-Fi networks
  wifiMulti.addAP("SSID1", "pwd1");
  wifiMulti.addAP("SSID2", "pwd2");
  wifiMulti.addAP("SSID3", "pwd3");
  wifiMulti.addAP("SSID4", "pwd4");

  // Connects automatically to whichever known network has the strongest signal
  // Keep trying indefinitely, but alert the PY32F030 after 15 seconds if offline
  unsigned long wifiStart = millis();
  bool sentTimeoutErr = false;

  while (wifiMulti.run() != WL_CONNECTED) {
    if (!sentTimeoutErr && (millis() - wifiStart >= 15000)) {
      ScorePacket errPkt;
      errPkt.flags |= (1 << 1); // Set Error bit (Bit 1)
      sendPacket(errPkt);
      sentTimeoutErr = true;    // Send error once, then keep waiting cleanly
    }
    delay(250);
  }

  // Fetch initial score immediately on boot
  fetchAndSendScore();
  lastPoll = millis();
}

void loop() {
  wifiMulti.run();      // Maintains connection to the best available AP
  if (millis() - lastPoll >= POLL_INTERVAL_MS) {
    lastPoll = millis();
    fetchAndSendScore();
  }
}