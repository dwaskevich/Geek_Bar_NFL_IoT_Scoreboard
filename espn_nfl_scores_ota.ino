#include <ESP8266WiFi.h>
#include <ESP8266WiFiMulti.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <ArduinoOTA.h>
#include <ArduinoJson.h>
#include <EEPROM.h>

// --- Configuration ---
const char* OTA_PASSWORD = "geekbar"; // Password required when uploading wirelessly via Arduino IDE
const char* ESPN_URL     = "https://site.api.espn.com/apis/site/v2/sports/football/nfl/scoreboard";

const unsigned long POLL_INTERVAL_MS = 30000; // Poll ESPN every 30 seconds
unsigned long lastPoll = 0;

ESP8266WiFiMulti wifiMulti;
ESP8266WebServer server(80);

char targetTeam[4] = "CHI"; // Defaults to Chicago unless changed via webpage
char hostName[24];         // Unique per chip: e.g., "scoreboard-292c08"

const char* NFL_TEAMS[] = {
  "ARI","ATL","BAL","BUF","CAR","CHI","CIN","CLE",
  "DAL","DEN","DET","GB", "HOU","IND","JAX","KC",
  "LV", "LAC","LAR","MIA","MIN","NE", "NO", "NYG",
  "NYJ","PHI","PIT","SF", "SEA","TB", "TEN","WSH"
};

// 12-Byte UART Packet Structure
struct __attribute__((packed)) ScorePacket {
  uint8_t sync1 = 0xAA;
  uint8_t sync2 = 0x55;
  uint8_t state = 0;       // 0=None, 1=Pre, 2=Live, 3=Final
  uint8_t teamScore = 0;
  uint8_t oppScore = 0;
  uint8_t period = 0;
  char    oppAbbr[3] = {'-', '-', '-'};
  uint8_t ledMode = 0;     // 0=Idle, 1=Green(Win), 2=Yellow(Tie), 3=Red(Lose)
  uint8_t flags = 0;       // Bit 0: Home, Bit 1: Err, Bits 2-3: Team TO, Bits 4-5: Opp TO, Bits 6-7: Poss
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

// --- EEPROM Persistence ---
void loadSavedTeam() {
  EEPROM.begin(8);
  if (EEPROM.read(0) == 0x42) {
    for (int i = 0; i < 3; i++) targetTeam[i] = EEPROM.read(1 + i);
    targetTeam[3] = '\0';
  }
}

void saveTeam(const String& team) {
  EEPROM.write(0, 0x42);
  for (int i = 0; i < 3; i++) {
    char c = (i < (int)team.length()) ? team[i] : '\0';
    EEPROM.write(1 + i, c);
    targetTeam[i] = c;
  }
  targetTeam[3] = '\0';
  EEPROM.commit();
}

// --- ESPN API Fetch & Stream Filter ---
void fetchAndSendScore() {
  ScorePacket pkt;

  if (wifiMulti.run() != WL_CONNECTED) {
    pkt.flags |= (1 << 1); // Set error bit
    sendPacket(pkt);
    return;
  }

  std::unique_ptr<BearSSL::WiFiClientSecure> client(new BearSSL::WiFiClientSecure);
  client->setInsecure();
  client->setBufferSizes(16384, 512);

  HTTPClient https;
  https.useHTTP10(true);
  https.setTimeout(15000);

  if (https.begin(*client, ESPN_URL)) {
    https.addHeader("Accept-Encoding", "identity");
    https.setUserAgent("ESP8266");
    int httpCode = https.GET();

    if (httpCode == HTTP_CODE_OK) {
      JsonDocument filter;
      JsonObject eventFilter = filter["events"].add<JsonObject>();
      eventFilter["status"]["period"] = true;
      eventFilter["status"]["type"]["state"] = true;

      JsonObject compFilter = eventFilter["competitions"].add<JsonObject>();
      compFilter["situation"]["homeTimeouts"] = true;
      compFilter["situation"]["awayTimeouts"] = true;
      compFilter["situation"]["possession"]   = true;

      JsonObject competitorFilter = compFilter["competitors"].add<JsonObject>();
      competitorFilter["homeAway"] = true;
      competitorFilter["score"] = true;
      competitorFilter["team"]["id"] = true;
      competitorFilter["team"]["abbreviation"] = true;

      JsonDocument doc;
      DeserializationError err = deserializeJson(
          doc, https.getStream(),
          DeserializationOption::Filter(filter),
          DeserializationOption::NestingLimit(16)
      );

      if (!err) {
        for (JsonObject event : doc["events"].as<JsonArray>()) {
          JsonObject comp = event["competitions"][0];
          JsonArray competitors = comp["competitors"].as<JsonArray>();

          bool foundGame = false;
          for (JsonObject teamObj : competitors) {
            const char* abbr = teamObj["team"]["abbreviation"] | "";
            if (strcmp(abbr, targetTeam) == 0) {
              foundGame = true;
              break;
            }
          }

          if (foundGame) {
            const char* stateStr = event["status"]["type"]["state"] | "pre";
            if (strcmp(stateStr, "pre") == 0)       pkt.state = 1;
            else if (strcmp(stateStr, "in") == 0)   pkt.state = 2;
            else if (strcmp(stateStr, "post") == 0) pkt.state = 3;

            pkt.period = event["status"]["period"] | 0;

            bool targetIsHome = false;
            String targetTeamId = "";

            for (JsonObject teamObj : competitors) {
              const char* abbr     = teamObj["team"]["abbreviation"] | "---";
              const char* id       = teamObj["team"]["id"] | "";
              uint8_t score        = atoi(teamObj["score"] | "0");
              const char* homeAway = teamObj["homeAway"] | "away";

              if (strcmp(abbr, targetTeam) == 0) {
                pkt.teamScore = score;
                targetTeamId = id;
                if (strcmp(homeAway, "home") == 0) {
                  targetIsHome = true;
                  pkt.flags |= (1 << 0);
                }
              } else {
                pkt.oppScore = score;
                memset(pkt.oppAbbr, ' ', 3);
                size_t len = strlen(abbr);
                memcpy(pkt.oppAbbr, abbr, len > 3 ? 3 : len);
              }
            }

            // Pack Timeouts (Bits 2..5) & Possession (Bits 6..7)
            uint8_t teamTimeouts = 0;
            uint8_t oppTimeouts  = 0;
            uint8_t possession   = 0;

            if (pkt.state == 1) {
              teamTimeouts = 3;
              oppTimeouts  = 3;
            } else if (pkt.state == 2 && !comp["situation"].isNull()) {
              uint8_t homeTO = comp["situation"]["homeTimeouts"] | 3;
              uint8_t awayTO = comp["situation"]["awayTimeouts"] | 3;
              teamTimeouts = targetIsHome ? homeTO : awayTO;
              oppTimeouts  = targetIsHome ? awayTO : homeTO;

              const char* possId = comp["situation"]["possession"] | "";
              if (strlen(possId) > 0 && targetTeamId.length() > 0) {
                possession = (targetTeamId == possId) ? 1 : 2;
              }
            }

            pkt.flags |= ((teamTimeouts & 0x03) << 2);
            pkt.flags |= ((oppTimeouts  & 0x03) << 4);
            pkt.flags |= ((possession   & 0x03) << 6);

            // Compute LED color state
            if (pkt.state >= 2) {
              if (pkt.teamScore > pkt.oppScore)      pkt.ledMode = 1; // Winning (Green)
              else if (pkt.teamScore == pkt.oppScore) pkt.ledMode = 2; // Tie (Yellow)
              else                                  pkt.ledMode = 3; // Losing (Red)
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

// --- Web Server Handlers ---
void handleRoot() {
  String html = F("<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<style>body{font-family:sans-serif;text-align:center;margin-top:40px;background:#111;color:#fff}"
                  "select,button{font-size:1.3rem;padding:10px 16px;margin:10px;border-radius:8px}"
                  "p{color:#888;font-size:0.9rem}</style></head><body>"
                  "<h2>NFL Scoreboard</h2><p>");
  html += hostName;
  html += F("</p><form action='/set' method='POST'><select name='t'>");

  for (int i = 0; i < 32; i++) {
    html += "<option value='";
    html += NFL_TEAMS[i];
    html += "'";
    if (strcmp(targetTeam, NFL_TEAMS[i]) == 0) html += " selected";
    html += ">";
    html += NFL_TEAMS[i];
    html += "</option>";
  }

  html += F("</select><br><button type='submit'>Save &amp; Update</button></form></body></html>");
  server.send(200, "text/html", html);
}

void handleSet() {
  if (server.hasArg("t")) {
    String sel = server.arg("t");
    sel.trim();
    sel.toUpperCase();
    if (sel.length() >= 2 && sel.length() <= 3) {
      saveTeam(sel);
      fetchAndSendScore();
      lastPoll = millis();
    }
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

// --- ArduinoOTA Setup ---
void setupOTA() {
  ArduinoOTA.setHostname(hostName);
  ArduinoOTA.setPassword(OTA_PASSWORD);

  ArduinoOTA.onStart([]() {
    // Pause web server & put Geek Bar into clean Idle state during flash write
    server.stop();
    ScorePacket idlePkt;
    sendPacket(idlePkt);
  });

  ArduinoOTA.begin();
}

void setup() {
  Serial.begin(115200);

  // Clear any stale SDK Wi-Fi cache and prevent auto-saving rogue networks
  WiFi.persistent(true);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  WiFi.persistent(false);

  snprintf(hostName, sizeof(hostName), "scoreboard-%06x", ESP.getChipId());
  WiFi.hostname(hostName);

  loadSavedTeam();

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

  MDNS.begin(hostName);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/set", HTTP_POST, handleSet);
  server.begin();

  setupOTA();

  // Trigger initial ESPN fetch 2 seconds after boot so web/OTA respond immediately
  lastPoll = millis() - POLL_INTERVAL_MS + 2000;
}

void loop() {
  wifiMulti.run();
  MDNS.update();
  server.handleClient();
  ArduinoOTA.handle();

  if (millis() - lastPoll >= POLL_INTERVAL_MS) {
    lastPoll = millis();
    fetchAndSendScore();
  }
}
