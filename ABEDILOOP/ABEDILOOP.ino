/*
 * =====================================================
 * ABEDILOOP WIRELOOP GAME - FINAL (Best Score + Client Sound)
 * =====================================================
 * Touch detection: wire pin (GPIO 13) is OUTPUT LOW,
 * probe pin (GPIO 12) is INPUT_PULLUP.
 * Touching connects them → probe reads LOW.
 * Buzzer Pin: GPIO14
 * LED Pin: GPIO15
 * WiFi AP: ABEDILOOP / Password: 12345678
 * WebSocket on port 81, HTTP on port 80.
 * =====================================================
 * DNS redirection added: any domain resolves to 192.168.4.1
 * =====================================================
 */

#include <WiFi.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <DNSServer.h>   // <-- ADDED for DNS redirection

// =====================================================
// CONFIGURATION
// =====================================================

#define DEBOUNCE_DELAY 10            // ms – short delay to filter contact bounce
#define CONTINUOUS_TOUCH_INTERVAL 1000 // ms – count an extra touch every second while held
#define MAX_RESULTS 50               // Keep last 50 games in memory

const char* ssid = "ABEDILOOP1";
const char* password = "12345678";

#define PIN_WIRE       13   // OUTPUT LOW (copper wire)
#define PIN_PROBE      12   // INPUT_PULLUP (probe)
#define PIN_BUZZER     16
#define PIN_LED        15

#define TOUCH_LED_MS   200

// =====================================================
// GLOBAL OBJECTS
// =====================================================

WebSocketsServer webSocket = WebSocketsServer(81, "/ws");
AsyncWebServer server(80);
DNSServer dnsServer;          // <-- ADDED DNS server object

struct PlayerData {
  int touches = 0;
  float elapsed = 0;
  float remaining = 60; // Will be overwritten by gameDuration
  String status = "waiting";
  String position = "-";
  String name = "Player";
  bool isRegistered = false;
};

struct GameResult {
  unsigned long timestamp;
  String player1Name;
  String player2Name;
  int player1Touches;
  int player2Touches;
  int duration;
  int winner;
  int runner;
};

GameResult results[MAX_RESULTS];
int resultCount = 0;

PlayerData players[2];
int activePlayer = -1;
String gamePhase = "idle";
bool gameComplete = false;
bool resetAvailable = false;

int gameDuration = 60; // Default Level 1

unsigned long lastMillis = 0;
unsigned long touchTimestamp = 0;
bool ledState = false;

unsigned long lastTimerBroadcast = 0;

// ========== Touch state variables ==========
bool isTouching = false;
unsigned long lastContinuousIncrement = 0;
unsigned long lastEdgeTime = 0;

// Melodies
const int MELODY_SUCCESS[] = {200, 300, 200, 400, 200, 500, 300, 600};
const int MELODY_ERROR[] = {300, 200, 300, 150};
const int MELODY_TOUCH[] = {80, 800};
const int MELODY_BEEP[] = {100, 1000};
const int MELODY_GAMEOVER[] = {300, 300, 300, 200, 300, 250, 400, 200};
const int MELODY_VICTORY[] = {150, 523, 150, 659, 150, 784, 200, 1047};

// =====================================================
// MELODY PLAYBACK (on buzzer)
// =====================================================

void playMelody(const int* melody, int length, int noteDuration = 200) {
  for (int i = 0; i < length; i += 2) {
    int duration = melody[i];
    int frequency = melody[i + 1];
    if (frequency > 0) {
      tone(PIN_BUZZER, frequency, duration);
    }
    delay(duration + 50);
  }
  noTone(PIN_BUZZER);
}

void playSuccessMelody() { playMelody(MELODY_SUCCESS, 8); }
void playErrorMelody()   { playMelody(MELODY_ERROR, 4); }
void playTouchMelody()   { playMelody(MELODY_TOUCH, 2); }
void playBeep()          { playMelody(MELODY_BEEP, 2); }
void playGameOverMelody(){ playMelody(MELODY_GAMEOVER, 8); }
void playVictoryMelody() { playMelody(MELODY_VICTORY, 8, 150); }

// =====================================================
// NEW: Broadcast sound event to client
// =====================================================

void broadcastSound(String event) {
  StaticJsonDocument<64> doc;
  doc["type"] = "sound";
  doc["event"] = event;
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

// =====================================================
// WEBSOCKET BROADCAST
// =====================================================

void computeBestScore(String &bestName, int &bestTouches) {
  bestTouches = -1;
  bestName = "";
  unsigned long now = millis();
  for (int i = 0; i < resultCount; i++) {
    if (now - results[i].timestamp > 12UL * 3600UL * 1000UL) continue;

    int p1T = results[i].player1Touches;
    int p2T = results[i].player2Touches;

    if (bestTouches == -1 || p1T < bestTouches) {
      bestTouches = p1T;
      bestName = results[i].player1Name;
    } else if (p1T == bestTouches) {
      bestName += " | " + results[i].player1Name;
    }

    if (bestTouches == -1 || p2T < bestTouches) {
      bestTouches = p2T;
      bestName = results[i].player2Name;
    } else if (p2T == bestTouches) {
      bestName += " | " + results[i].player2Name;
    }
  }
  if (bestTouches == -1) {
    bestName = "—";
    bestTouches = 0;
  }
}

void broadcastState() {
  StaticJsonDocument<600> doc;
  doc["type"] = "state";
  JsonObject p1 = doc["data"].createNestedObject("player1");
  p1["elapsed"] = players[0].elapsed;
  p1["remaining"] = players[0].remaining;
  p1["touches"] = players[0].touches;
  p1["status"] = players[0].status;
  p1["position"] = players[0].position;
  JsonObject p2 = doc["data"].createNestedObject("player2");
  p2["elapsed"] = players[1].elapsed;
  p2["remaining"] = players[1].remaining;
  p2["touches"] = players[1].touches;
  p2["status"] = players[1].status;
  p2["position"] = players[1].position;
  doc["data"]["activePlayer"] = (activePlayer == -1) ? nullptr : (activePlayer == 0 ? "1" : "2");
  doc["data"]["gamePhase"] = gamePhase;
  doc["data"]["winner"] = gameComplete ? (players[0].position == "1st" ? "1" : players[0].position == "DRAW" ? nullptr : "2") : nullptr;
  doc["data"]["runner"] = gameComplete ? (players[0].position == "2nd" ? "1" : players[0].position == "DRAW" ? nullptr : "2") : nullptr;
  doc["data"]["resetVisible"] = resetAvailable;

  String bestName;
  int bestTouches;
  computeBestScore(bestName, bestTouches);
  doc["data"]["bestPlayerName"] = bestName;
  doc["data"]["bestTouches"] = bestTouches;

  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

void broadcastTouch(int playerIndex) {
  StaticJsonDocument<128> doc;
  doc["type"] = "touch";
  doc["player"] = playerIndex == 0 ? "1" : "2";
  doc["count"] = players[playerIndex].touches;
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

void broadcastTimer(int playerIndex) {
  StaticJsonDocument<128> doc;
  doc["type"] = "timer";
  doc["player"] = playerIndex == 0 ? "1" : "2";
  doc["remaining"] = players[playerIndex].remaining;
  doc["elapsed"] = players[playerIndex].elapsed;
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

void broadcastStatus(int playerIndex) {
  StaticJsonDocument<128> doc;
  doc["type"] = "status";
  doc["player"] = playerIndex == 0 ? "1" : "2";
  doc["status"] = players[playerIndex].status;
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

void broadcastPhase() {
  StaticJsonDocument<128> doc;
  doc["type"] = "phase";
  doc["phase"] = gamePhase;
  doc["activePlayer"] = (activePlayer == -1) ? nullptr : (activePlayer == 0 ? "1" : "2");
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

void broadcastWinner() {
  StaticJsonDocument<128> doc;
  doc["type"] = "winner";
  if (players[0].position == "DRAW") {
    doc["winner"] = nullptr;
    doc["runner"] = nullptr;
  } else {
    doc["winner"] = players[0].position == "1st" ? "1" : "2";
    doc["runner"] = players[0].position == "2nd" ? "1" : "2";
  }
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

void broadcastReset() {
  StaticJsonDocument<128> doc;
  doc["type"] = "reset";
  String output;
  serializeJson(doc, output);
  webSocket.broadcastTXT(output);
}

// =====================================================
// GAME LOGIC
// =====================================================

void resetGame() {
  gameDuration = 60; 
  for (int i = 0; i < 2; i++) {
    players[i].touches = 0;
    players[i].elapsed = 0;
    players[i].remaining = gameDuration;
    players[i].status = "waiting";
    players[i].position = "-";
    players[i].name = "Player"; 
    players[i].isRegistered = false;
  }
  activePlayer = -1;
  gamePhase = "idle";
  gameComplete = false;
  resetAvailable = false;
  lastMillis = millis();
  broadcastState();
  broadcastReset();
}

void startPlayerTurn(int playerIndex) {
  if (playerIndex < 0 || playerIndex > 1) return;
  players[playerIndex].touches = 0;
  players[playerIndex].elapsed = 0;
  players[playerIndex].remaining = gameDuration;
  players[playerIndex].status = "playing";
  activePlayer = playerIndex;
  gamePhase = (playerIndex == 0) ? "p1_playing" : "p2_playing";
  lastMillis = millis();
  
  int otherPlayer = 1 - playerIndex;
  if (players[otherPlayer].status != "finished") {
      players[otherPlayer].status = "waiting";
      broadcastStatus(otherPlayer);
  }
  
  broadcastStatus(playerIndex);
  broadcastPhase();
  broadcastTimer(playerIndex);
  broadcastState();
}

void finishPlayerTurn() {
  if (activePlayer == -1) return;
  players[activePlayer].status = "finished";
  broadcastStatus(activePlayer);
  if (players[0].status == "finished" && players[1].status == "finished") {
    if (players[0].touches < players[1].touches) {
      players[0].position = "1st";
      players[1].position = "2nd";
    } else if (players[1].touches < players[0].touches) {
      players[0].position = "2nd";
      players[1].position = "1st";
    } else {
      players[0].position = "DRAW";
      players[1].position = "DRAW";
    }
    gameComplete = true;
    gamePhase = "done";
    resetAvailable = true;
    activePlayer = -1;
    playVictoryMelody();
    broadcastSound("victory");   // <-- new
    
    GameResult res;
    res.timestamp = millis();
    res.player1Name = players[0].name;
    res.player2Name = players[1].name;
    res.player1Touches = players[0].touches;
    res.player2Touches = players[1].touches;
    res.duration = gameDuration;
    
    if (players[0].position == "1st") {
      res.winner = 1;
      res.runner = 2;
    } else if (players[1].position == "1st") {
      res.winner = 2;
      res.runner = 1;
    } else {
      res.winner = 0;
      res.runner = 0;
    }
    
    if (resultCount < MAX_RESULTS) {
      results[resultCount++] = res;
    } else {
      for(int i = 0; i < MAX_RESULTS - 1; i++) {
        results[i] = results[i+1];
      }
      results[MAX_RESULTS - 1] = res;
    }
    
    broadcastWinner();
    broadcastState();
  } else {
    int nextPlayer = 1 - activePlayer;
    if (players[nextPlayer].status == "waiting") {
      gamePhase = (nextPlayer == 0) ? "p1_ready" : "p2_ready";
      activePlayer = nextPlayer;
      broadcastPhase();
      broadcastState();
    }
  }
}

// =====================================================
// TOUCH DETECTION
// =====================================================

void handleWireTouch() {
  if (activePlayer == -1 || gamePhase == "idle" || gamePhase == "done") return;
  if (players[activePlayer].status != "playing") return;

  int probeState = digitalRead(PIN_PROBE);
  bool touching = (probeState == LOW);
  unsigned long now = millis();

  if (touching) {
    if (!isTouching) {
      if (now - lastEdgeTime > DEBOUNCE_DELAY) {
        players[activePlayer].touches++;
        digitalWrite(PIN_LED, HIGH);
        ledState = true;
        touchTimestamp = now;
        playTouchMelody();
        broadcastSound("touch");   // <-- new
        broadcastTouch(activePlayer);
        broadcastState();
        
        isTouching = true;
        lastContinuousIncrement = now;
        lastEdgeTime = now;
      }
    } else {
      if (now - lastContinuousIncrement >= CONTINUOUS_TOUCH_INTERVAL) {
        players[activePlayer].touches++;
        digitalWrite(PIN_LED, HIGH);
        ledState = true;
        touchTimestamp = now;
        playTouchMelody();
        broadcastSound("touch");   // <-- new
        broadcastTouch(activePlayer);
        broadcastState();
        lastContinuousIncrement = now;
      }
    }
  } else {
    isTouching = false;
    lastEdgeTime = now;
  }
}

// =====================================================
// TIMER UPDATE
// =====================================================

void updateTimer() {
  if (activePlayer == -1 || gamePhase == "idle" || gamePhase == "done") return;
  if (players[activePlayer].status != "playing") return;
  unsigned long currentMillis = millis();
  float deltaTime = (currentMillis - lastMillis) / 1000.0;
  if (deltaTime >= 0.1) {
    players[activePlayer].elapsed += deltaTime;
    players[activePlayer].remaining -= deltaTime;
    if (players[activePlayer].remaining <= 5 && players[activePlayer].remaining > 0) {
      if (floor(players[activePlayer].remaining) != floor(players[activePlayer].remaining + deltaTime)) {
        playBeep();
        broadcastSound("beep");   // <-- new
      }
    }
    if (players[activePlayer].remaining <= 0) {
      players[activePlayer].remaining = 0;
      playGameOverMelody();
      broadcastSound("gameover"); // <-- new
      finishPlayerTurn();
      broadcastState();
    } else {
      broadcastTimer(activePlayer);
    }
    lastMillis = currentMillis;
  }
}

// =====================================================
// WEBSOCKET EVENT HANDLER
// =====================================================

void webSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  switch(type) {
    case WStype_DISCONNECTED:
      Serial.printf("[WS] Client %u disconnected\n", num);
      break;
    case WStype_CONNECTED:
      Serial.printf("[WS] Client %u connected\n", num);
      broadcastState();
      break;
    case WStype_TEXT: {
      StaticJsonDocument<256> doc;
      DeserializationError error = deserializeJson(doc, payload, length);
      if (error) {
        Serial.println("[WS] JSON parse error");
        return;
      }
      String type = doc["type"];

      if (type == "login") {
        String playerName = doc["playerName"] | "Player";
        int playerIndex = -1;
        
        if (!players[0].isRegistered) {
          playerIndex = 0;
        } else if (!players[1].isRegistered) {
          playerIndex = 1;
        } else {
          StaticJsonDocument<128> response;
          response["type"] = "login_response";
          response["success"] = false;
          response["message"] = "Both players already registered";
          String output;
          serializeJson(response, output);
          webSocket.sendTXT(num, output);
          return;
        }

        if (playerIndex == 0) {
            int level = doc["level"] | 1;
            if (level == 1) gameDuration = 60;
            else if (level == 2) gameDuration = 45;
            else if (level == 3) gameDuration = 30;
            else gameDuration = 60; 
            
            players[0].remaining = gameDuration;
            players[1].remaining = gameDuration;
        }

        StaticJsonDocument<128> response;
        response["type"] = "login_response";

        players[playerIndex].name = playerName;
        players[playerIndex].status = "waiting";
        players[playerIndex].isRegistered = true; 
        
        response["success"] = true;
        response["player"] = playerIndex == 0 ? "1" : "2";
        playSuccessMelody();
        broadcastSound("success");   // <-- new

        if (players[0].isRegistered && players[1].isRegistered && players[0].status == "waiting" && players[1].status == "waiting") {
          activePlayer = 0;
          gamePhase = "p1_ready";
          Serial.println("Both players logged in → p1_ready");
          broadcastPhase();
          broadcastState();
        } else {
          broadcastState();
        }

        String output;
        serializeJson(response, output);
        webSocket.sendTXT(num, output);

      } else if (type == "play") {
        if (activePlayer != -1 && players[activePlayer].status == "waiting") {
          startPlayerTurn(activePlayer);
        }
      } else if (type == "reset") {
        if (resetAvailable) {
          resetGame();
        }
      } else if (type == "download_results") {
        String csv = "Game,Participants,Winner,Runner,Duration (s),Winner Touches,Runner Touches\n";
        int gameNum = 1;
        for(int i = 0; i < resultCount; i++) {
            if (millis() - results[i].timestamp > 12UL * 3600UL * 1000UL) continue;
            
            String participants = results[i].player1Name + " vs " + results[i].player2Name;
            String wName = (results[i].winner == 1) ? results[i].player1Name : (results[i].winner == 2) ? results[i].player2Name : "DRAW";
            String rName = (results[i].winner == 1) ? results[i].player2Name : (results[i].winner == 2) ? results[i].player1Name : "DRAW";
            
            int winnerTouches = 0, runnerTouches = 0;
            if (results[i].winner == 1) {
                winnerTouches = results[i].player1Touches;
                runnerTouches = results[i].player2Touches;
            } else if (results[i].winner == 2) {
                winnerTouches = results[i].player2Touches;
                runnerTouches = results[i].player1Touches;
            } else {
                winnerTouches = results[i].player1Touches;
                runnerTouches = results[i].player1Touches;
            }
            
            csv += String(gameNum++) + "," + participants + "," + wName + "," + rName + "," + String(results[i].duration) + "," + String(winnerTouches) + "," + String(runnerTouches) + "\n";
        }
        webSocket.sendTXT(num, csv);
      } else if (type == "debug_start") {
        if (players[0].status == "waiting" && players[1].status == "waiting") {
          activePlayer = 0;
          gamePhase = "p1_ready";
          broadcastPhase();
          broadcastState();
          Serial.println("DEBUG: forced p1_ready");
        }
      } else if (type == "debug_finish") {
        if (activePlayer != -1 && players[activePlayer].status == "playing") {
          players[activePlayer].remaining = 0;
          finishPlayerTurn();
          Serial.println("DEBUG: forced finish");
        }
      }
      break;
    }
    default:
      break;
  }
}

// =====================================================
// SETUP & LOOP
// =====================================================

void setup() {
  Serial.begin(115200);
  Serial.println("\n\n=== ABEDILOOP WIRELOOP GAME (Client Sound) ===");

  pinMode(PIN_WIRE, OUTPUT);
  digitalWrite(PIN_WIRE, LOW);
  pinMode(PIN_PROBE, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  noTone(PIN_BUZZER);

  if(!LittleFS.begin(true)){
    Serial.println("LittleFS Mount Failed");
    return;
  }
  if(!LittleFS.exists("/index.html")){
    Serial.println("ERROR: /index.html not found in LittleFS!");
  } else {
    Serial.println("index.html found.");
  }

  resetGame();

  WiFi.softAP(ssid, password);
  IPAddress IP = WiFi.softAPIP();
  Serial.print("AP IP: "); Serial.println(IP);
  Serial.print("SSID: "); Serial.println(ssid);
  Serial.print("Password: "); Serial.println(password);

  // ---------- DNS server start ----------
  dnsServer.start(53, "*", IP);   // respond to any domain with our IP
  Serial.println("DNS server active: any domain name resolves to " + IP.toString());
  // -------------------------------------

  webSocket.begin();
  webSocket.onEvent(webSocketEvent);
  Serial.println("WebSocket on port 81, path /ws");

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(LittleFS, "/index.html", "text/html");
  });
  server.serveStatic("/", LittleFS, "/");
  server.onNotFound([](AsyncWebServerRequest *request){
    request->send(LittleFS, "/index.html", "text/html");
  });
  server.begin();
  Serial.println("HTTP server on port 80");

  lastMillis = millis();
  lastTimerBroadcast = millis();

  Serial.println("=== System Ready ===");
  Serial.println("Touch detection: state‑machine with 10ms debounce + 1s continuous counting.");
  Serial.println("Client sound broadcasting enabled.");
}

void loop() {
  dnsServer.processNextRequest();   // <-- ADDED: handle DNS queries
  webSocket.loop();
  handleWireTouch();
  updateTimer();
  if (ledState && (millis() - touchTimestamp >= TOUCH_LED_MS)) {
    digitalWrite(PIN_LED, LOW);
    ledState = false;
  }
  delay(5);
}