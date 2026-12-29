
#include "Clockface.h"
#include <CWWeather.h>

unsigned long lastMillis = 0;

// TODO document size
static DynamicJsonDocument doc(32768);

Clockface::Clockface(Adafruit_GFX *display)
{
  _display = display;
  Locator::provide(display);
}

void Clockface::setup(CWDateTime *dateTime)
{
  this->_dateTime = dateTime;
  drawSplashScreen(0xFFE0, "Downloading");

  if (deserializeDefinition()) {
    clockfaceSetup();
  }
}

void Clockface::drawSplashScreen(uint16_t color, const char *msg) {
  
  Locator::getDisplay()->fillRect(0, 0, 64, 64, 0);
  Locator::getDisplay()->drawBitmap(19, 18, CW_ICON_CANVAS, 27, 32, color);
  
  StatusController::getInstance()->printCenter("- Canvas -", 7);
  StatusController::getInstance()->printCenter(msg, 61);
}

void Clockface::update()
{
  // Render animation
  clockfaceLoop();

  // Swap to the night face when the sun goes down (or at the configured hours)
  maybeSwitchFace();

  // Update Date/Time - Using a fixed interval (1000 milliseconds)
  if (millis() - lastMillis >= 1000)
  {
    refreshDateTime();
    lastMillis = millis();
  }

  // Values come from the generic cw-commons provider (CWWeather.h); the face
  // substitutes {variable} placeholders and redraws dynamic elements when the
  // provider's generation changes. Sun mode needs is_day even when the theme
  // draws no weather.
  CWWeather *weather = CWWeather::getInstance();
  weather->update();
  if (weather->generation() != _dynGen)
  {
    _dynGen = weather->generation();
    redrawDynamic();
  }
}

// ---------------------------------------------------------------------------
// Night face
//
// A second description file can replace the day one when it is dark. Two ways
// to decide: the hours range, or the is_day flag that Open-Meteo reports for the
// weather location (so the switch follows the real sunrise/sunset instead of a
// fixed hour). While the flag is still unknown - at boot, or between a reload
// and the next fetch - the hours range is used as a stand-in, so the wrong face
// never sits on screen for long.
// ---------------------------------------------------------------------------
void Clockface::loadNightConfig()
{
  ClockwiseParams *params = ClockwiseParams::getInstance();
  params->load();

  _nightFile = params->nightFile;
  _nightFile.trim();
  if (_nightFile.endsWith(".json"))
    _nightFile.remove(_nightFile.length() - 5);   // the URL adds it back

  _nightMode = params->nightMode;
  _nightStart = params->nightStart % 24;
  _nightEnd = params->nightEnd % 24;

  _nightActive = isNightNow();

  _nightUsable = !_nightFile.isEmpty() && _nightFile != params->canvasFile;
  _activeFile = (_nightActive && _nightUsable) ? _nightFile : params->canvasFile;

  if (!_nightUsable)
    _nightActive = false;

  Serial.printf("[Canvas] night face '%s' by %s, hours %02u-%02u -> %s\n",
                _nightFile.isEmpty() ? "-" : _nightFile.c_str(),
                _nightMode ? "sun" : "hours", _nightStart, _nightEnd,
                _nightActive ? "night" : "day");

  // Sun mode has to ask the provider for is_day even if the theme draws none.
  if (_nightMode == 1 && !_nightFile.isEmpty())
    CWWeather::getInstance()->markDue();
}

bool Clockface::isNightNow()
{
  if (_nightFile.isEmpty())
    return false;

  if (_nightMode == 1 && CWWeather::getInstance()->sunKnown())
    return !CWWeather::getInstance()->isDay();

  if (_nightStart == _nightEnd)
    return false;                                  // empty range

  int hour = _dateTime ? _dateTime->getHour24() : 0;

  return (_nightStart < _nightEnd)
             ? (hour >= _nightStart && hour < _nightEnd)
             : (hour >= _nightStart || hour < _nightEnd);   // wraps midnight
}

void Clockface::maybeSwitchFace()
{
  // Day and night pointing at the same file: nothing to switch to. Flipping
  // _nightActive every tick would reload the same descriptor forever.
  if (!_nightUsable)
    return;

  if (millis() - _nightCheckedAt < 2000)
    return;
  _nightCheckedAt = millis();

  bool night = isNightNow();
  if (night == _nightActive)
    return;

  bool previous = _nightActive;
  _nightActive = night;
  Serial.printf("[Canvas] switching to the %s face\n", night ? "night" : "day");

  // Keep the new state only if the descriptor actually loaded: a transient
  // failure retries on the next tick instead of sticking on the error screen.
  if (!reload())
    _nightActive = previous;
}

void Clockface::setFont(const char *fontName)
{

  if (strcmp(fontName, "picopixel") == 0)
  {
    Locator::getDisplay()->setFont(&Picopixel);
  }
  else if (strcmp(fontName, "square") == 0)
  {
    Locator::getDisplay()->setFont(&atariFont);
  }
  else if (strcmp(fontName, "big") == 0)
  {
    Locator::getDisplay()->setFont(&hour8pt7b);
  }
  else if (strcmp(fontName, "medium") == 0)
  {
    Locator::getDisplay()->setFont(&minute7pt7b);
  }
  else
  {
    Locator::getDisplay()->setFont();
  }
}

void Clockface::renderText(String text, JsonVariantConst value)
{
  int16_t x1, y1;
  uint16_t w, h;

  setFont(value["font"] | "");

  Locator::getDisplay()->getTextBounds(text, 0, 0, &x1, &y1, &w, &h);

  // BG Color
  Locator::getDisplay()->fillRect(
      value["x"].as<const uint16_t>() + x1,
      value["y"].as<const uint16_t>() + y1,
      w,
      h,
      value["bgColor"].as<const uint16_t>());

  Locator::getDisplay()->setTextColor(value["fgColor"].as<const uint16_t>());
  Locator::getDisplay()->setCursor(value["x"].as<const uint16_t>(), value["y"].as<const uint16_t>());
  Locator::getDisplay()->print(text);
}

// ---------------------------------------------------------------------------
// Dynamic elements (generic, domain-agnostic)
//
// Text elements whose content carries {variable} placeholders, and image
// elements with a "variable" + "map", are redrawn when the cw-commons
// provider's generation changes. The face substitutes strings; it never
// interprets a domain value.
//
//   { "type": "text", "content": "{tempC}C", "x": 46, "y": 1, ... }
//   { "type": "text", "content": "{weather}", ... }
//   { "type": "image", "variable": "weather", "x": 48, "y": 0,
//     "map": { "SUN": "<base64 PNG>", "MOON": "<base64 PNG>", ... },
//     "fallback": "<base64 PNG>" }
//
// Context keys: "weather" (condition name), "tempC" and "tempF" (bare
// numbers; the theme composes the unit, so no scale is hardcoded). Unknown
// values resolve to "".
// ---------------------------------------------------------------------------

// Local hour 0-23 for the provider's day/night fallback before the first fetch.
static int hourNow(CWDateTime *dt)
{
  return dt ? dt->getHour24() : 12;
}

static String lookupVar(const char *name, const String &weather,
                        const String &tc, const String &tf)
{
  if (strcmp(name, "weather") == 0) return weather;
  if (strcmp(name, "tempC") == 0)   return tc;
  if (strcmp(name, "tempF") == 0)   return tf;
  return String();
}



// Substitute the known {name} placeholders; anything else stays literal.
static void resolveVars(String &s, const String &weather,
                        const String &tc, const String &tf)
{
  static const char *keys[3] = {"weather", "tempC", "tempF"};
  const String *vals[3] = {&weather, &tc, &tf};

  for (int k = 0; k < 3; k++)
  {
    String token = String("{") + keys[k] + "}";
    s.replace(token, *vals[k]);
  }
}

void Clockface::addDynText(JsonVariantConst value)
{
  DynElement d;
  d.kind = 0;
  d.x = value["x"].as<const int16_t>();
  d.y = value["y"].as<const int16_t>();
  d.fg = value["fgColor"].as<const uint16_t>();
  d.bg = value["bgColor"].as<const uint16_t>();
  d.font = value["font"] | "glcd";
  d.content = value["content"].as<const char *>() ?: "";
  dyn.push_back(d);
}

void Clockface::addDynImage(JsonVariantConst value)
{
  DynElement d;
  d.kind = 1;
  d.x = value["x"].as<const int16_t>();
  d.y = value["y"].as<const int16_t>();
  d.bg = value["bgColor"].as<const uint16_t>() ?: 0;
  d.var = value["variable"].as<const char *>() ?: "";
  d.map = value["map"];
  d.fallback = value["fallback"] | "";
  dyn.push_back(d);
}

void Clockface::drawDynText(DynElement &d, const String &s)
{
  Adafruit_GFX *display = Locator::getDisplay();

  if (d.lastW > 0)
    display->fillRect(d.lastX, d.lastY, d.lastW, d.lastH, d.bg);

  if (s.isEmpty())
    return;

  setFont(d.font.c_str());

  int16_t x1, y1;
  uint16_t w, h;
  display->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);   // relative: add x/y once
  display->fillRect(d.x + x1, d.y + y1, w, h, d.bg);
  display->setTextColor(d.fg);
  display->setCursor(d.x, d.y);
  display->print(s);

  d.lastX = d.x + x1;
  d.lastY = d.y + y1;
  d.lastW = w;
  d.lastH = h;
}

void Clockface::drawDynImage(DynElement &d, const String &weather,
                             const String &tc, const String &tf)
{
  Adafruit_GFX *display = Locator::getDisplay();

  if (d.lastW > 0)
    display->fillRect(d.lastX, d.lastY, d.lastW, d.lastH, d.bg);

  String val = lookupVar(d.var.c_str(), weather, tc, tf);
  const char *png = nullptr;

  if (!val.isEmpty() && !d.map.isNull())
  {
    JsonVariantConst v = d.map[val.c_str()];
    if (!v.isNull())
      png = v.as<const char *>();
  }
  if ((png == nullptr || *png == '\0') && !d.fallback.isEmpty())
    png = d.fallback.c_str();

  if (png == nullptr || *png == '\0')
    return;

  renderImage(png, d.x, d.y);

  uint8_t w = 0, h = 0;
  getImageDimensions(png, w, h);
  d.lastX = d.x;
  d.lastY = d.y;
  d.lastW = w;
  d.lastH = h;
}

void Clockface::redrawDynamic()
{
  if (dyn.empty())
    return;

  const CWWeather *prov = CWWeather::getInstance();

  String weather, tc, tf;
  if (prov->code() >= 0)
  {
    weather = CWWeather::name(CWWeather::condition(
        prov->code(), prov->dayNow(hourNow(_dateTime))));
    if (prov->tempC() != -128)
    {
      tc = String(prov->tempC());
      tf = String(prov->tempF());
    }
  }

  Serial.printf("[Canvas] %u dynamic elements: weather=%s, tempC=%s, tempF=%s\n",
                (unsigned)dyn.size(), weather.c_str(), tc.c_str(), tf.c_str());

  for (DynElement &d : dyn)
  {
    if (d.kind == 0)
    {
      String s = d.content;
      resolveVars(s, weather, tc, tf);
      drawDynText(d, s);
    }
    else
    {
      drawDynImage(d, weather, tc, tf);
    }
  }
}

// Re-fetch and re-render the current theme without rebooting. Keeps the same
// object (no reallocation). The weather cache (code, temperature, is_day and
// the fetch timestamp) survives the switch: a reload must not trigger an
// immediate second TLS fetch, and the values are at most 30 minutes old.
bool Clockface::reload()
{
  sprites.clear();
  dyn.clear();            // references into the old document die with it

  drawSplashScreen(0xFFE0, "Reloading");

  if (!deserializeDefinition())
    return false;

  clockfaceSetup();
  return true;
}

void Clockface::refreshDateTime()
{

  JsonArrayConst elements = doc["setup"].as<JsonArrayConst>();
  for (JsonVariantConst value : elements)
  {
    const char *type = value["type"] | "";      // missing type: skip, not crash

    if (strcmp(type, "datetime") == 0)
    {
      renderText(_dateTime->getFormattedTime(value["content"].as<const char *>()), value);
    }
  }
}

void Clockface::clockfaceSetup()
{

  // Clear screen
  Locator::getDisplay()->fillRect(0, 0, 64, 64, doc["bgColor"].as<const uint16_t>());

  delay = doc["delay"].as<const uint16_t>();

  // Draw static elements
  renderElements(doc["setup"].as<JsonArrayConst>());

  // Draw Date/Time
  refreshDateTime();

  // Create sprites
  createSprites();

  // Dynamic elements appear with whatever the provider already has; the next
  // generation change fills them in if the first fetch has not landed yet.
  redrawDynamic();
}

void Clockface::createSprites()
{
  JsonArrayConst elements = doc["loop"].as<JsonArrayConst>();
  uint8_t width = 0;
  uint8_t height = 0;

  for (JsonVariantConst value : elements)
  {
    const char *type = value["type"] | "";      // missing type: skip, not crash

    if (strcmp(type, "sprite") == 0)
    {
      uint8_t ref = value["sprite"].as<const uint8_t>();

      std::shared_ptr<CustomSprite> s = std::make_shared<CustomSprite>(value["x"].as<const int8_t>(), value["y"].as<const int8_t>());

      getImageDimensions(doc["sprites"][ref][0]["image"].as<const char *>(), width, height);

      s.get()->_spriteReference = value["sprite"].as<const uint8_t>();
      s.get()->_totalFrames = doc["sprites"][ref].size();
      s.get()->setDimensions(width, height);
      sprites.push_back(s);
    }
  }
}

void Clockface::handleSpriteAnimation(std::shared_ptr<CustomSprite>& sprite) {
    uint8_t totalFrames = sprite->_totalFrames;
    uint32_t loopDelay = doc["loop"][sprite->_spriteReference]["loopDelay"].as<uint32_t>() ?: delay;
    uint16_t frameDelay = doc["loop"][sprite->_spriteReference]["frameDelay"].as<uint16_t>() ?: delay;

    if (millis() - sprite->_lastMillisSpriteFrames >= frameDelay && sprite->_currentFrameCount < totalFrames) {
        sprite->incFrame();

        // handle sprite movement
        handleSpriteMovement(sprite);

        // Render the frame of the sprite
        renderImage(doc["sprites"][sprite->_spriteReference][sprite->_currentFrame]["image"].as<const char *>(), sprite->getX(), sprite->getY());

        sprite->_currentFrameCount += 1;
        sprite->_lastMillisSpriteFrames = millis();
    }

    if (millis() - sprite->_lastResetTime >= loopDelay) {
        unsigned long currentMillis = millis();
        unsigned long currentSecond = _dateTime->getSecond();

        if ((currentSecond * 1000) % loopDelay == 0) {
            sprite->_currentFrameCount = 0;
            sprite->_lastResetTime = currentMillis;
        }
    }
}

void Clockface::handleSpriteMovement(std::shared_ptr<CustomSprite>& sprite) {
    unsigned long moveStartTime = doc["loop"][sprite->_spriteReference]["moveStartTime"].as<unsigned long>() ?: 1;
    unsigned long moveDuration = doc["loop"][sprite->_spriteReference]["moveDuration"].as<unsigned long>() ?: 0;
    int8_t moveInitialX = doc["loop"][sprite->_spriteReference]["x"].as<int8_t>() ?:0;
    int8_t moveInitialY = doc["loop"][sprite->_spriteReference]["y"].as<int8_t>() ?: 0;
    int8_t moveTargetX = doc["loop"][sprite->_spriteReference]["moveTargetX"].as<int8_t>() ?: -1;
    int8_t moveTargetY = doc["loop"][sprite->_spriteReference]["moveTargetY"].as<int8_t>() ?: -1;
    bool shouldReturnToOrigin = doc["loop"][sprite->_spriteReference]["shouldReturnToOrigin"].as<bool>() ?: false;

    // Check if the sprite is moving
    if (sprite->isMoving()) {
        unsigned long currentTime = millis();
        unsigned long elapsedTime = currentTime - sprite->_moveStartTime;
        float progress = (static_cast<float>(elapsedTime) / sprite->_moveDuration);

        int8_t oldX = sprite->getX();
        int8_t oldY = sprite->getY();
        int8_t newX = sprite->lerp(sprite->_moveInitialX, sprite->_moveTargetX, progress);
        int8_t newY = sprite->lerp(sprite->_moveInitialY, sprite->_moveTargetY, progress);
        int8_t originX = min(oldX, newX);
        int8_t originY = min(oldY, newY);
        int8_t drawWidth = sprite->getWidth() + max(oldX, newX) - originX;
        int8_t drawHeight = sprite->getHeight() + max(oldY, newY) - originY;

        // Erase the previous position
        Locator::getDisplay()->fillRect(
            originX,
            originY,
            drawWidth,
            drawHeight,
            doc["bgColor"].as<const uint16_t>());

        if (progress <= 1) {
            // Update the sprite's position
            sprite->setX(newX);
            sprite->setY(newY);

        } else if (sprite->shouldReturnToOrigin()) {
            // Movement is complete
            sprite->setX(sprite->_moveTargetX);
            sprite->setY(sprite->_moveTargetY);

            if (!sprite->_isReversing) {
                sprite->reverseMoving(moveInitialX, moveInitialY);
            }
        } else {
            sprite->stopMoving();
        }
    }

    if ((moveDuration > 0 && (moveTargetX > -1 || moveTargetY > -1)) && (millis() - sprite->_lastResetMoveTime >= moveStartTime)) {
        unsigned long currentMillis = millis();
        unsigned long currentSecond = _dateTime->getSecond();

        if ((currentSecond * 1000) % moveStartTime == 0) {
            sprite->_lastResetMoveTime = currentMillis;
            sprite->startMoving(moveTargetX, moveTargetY, moveDuration, shouldReturnToOrigin);
        }
    }
}

void Clockface::clockfaceLoop() {
    if (sprites.empty()) {
        return;
    }

    for (auto& sprite : sprites) {
        handleSpriteAnimation(sprite);
    }
}

void Clockface::renderElements(JsonArrayConst elements)
{
  for (JsonVariantConst value : elements)
  {
    const char *type = value["type"] | "";      // missing type: skip, not crash

    if (strcmp(type, "text") == 0)
    {
      const char *content = value["content"].as<const char *>() ?: "";
      if (strstr(content, "{"))
        addDynText(value);                      // template: redraw on change
      else
        renderText(content, value);
    }
    else if (strcmp(type, "fillrect") == 0)
    {
      Locator::getDisplay()->fillRect(
          value["x"].as<const uint16_t>(),
          value["y"].as<const uint16_t>(),
          value["width"].as<const uint16_t>(),
          value["height"].as<const uint16_t>(),
          value["color"].as<const uint16_t>());
    }
    else if (strcmp(type, "rect") == 0)
    {
      Locator::getDisplay()->drawRect(
          value["x"].as<const uint16_t>(),
          value["y"].as<const uint16_t>(),
          value["width"].as<const uint16_t>(),
          value["height"].as<const uint16_t>(),
          value["color"].as<const uint16_t>());
    }
    else if (strcmp(type, "line") == 0)
    {
      Locator::getDisplay()->drawLine(
          value["x"].as<const uint16_t>(),
          value["y"].as<const uint16_t>(),
          value["x1"].as<const uint16_t>(),
          value["y1"].as<const uint16_t>(),
          value["color"].as<const uint16_t>());
    }
    else if (strcmp(type, "image") == 0)
    {
      if (value["variable"].isNull())
        renderImage(value["image"].as<const char *>(),
                    value["x"].as<const uint8_t>(),
                    value["y"].as<const uint8_t>());
      else
        addDynImage(value);                     // state-mapped: redraw on change
    }
  }
}

bool Clockface::deserializeDefinition()
{
  WiFiClientSecure client;

  loadNightConfig();

  if (ClockwiseParams::getInstance()->canvasServer.isEmpty() || _activeFile.isEmpty()) {
    drawSplashScreen(0xC904, "Params werent set");
    return false;
  }


  String server = ClockwiseParams::getInstance()->canvasServer;
  String name = _activeFile;
  uint16_t port = 4443;

  // The address may be a bare host ("raw.githubusercontent.com") or a host plus
  // the path of any Clock Club fork, e.g.
  //   raw.githubusercontent.com/<user>/clock-club/refs/heads/main/shared
  // A full https:// URL and a trailing slash are tolerated too.
  server.trim();
  server.replace("https://", "");
  server.replace("http://", "");

  while (server.endsWith("/"))
    server.remove(server.length() - 1);

  String host = server;
  String file;

  int slash = server.indexOf('/');
  if (slash >= 0)
  {
    host = server.substring(0, slash);
    file = server.substring(slash);
  }

  if (host.startsWith("raw.") || host.endsWith("raw.githubusercontent.com"))
    port = 443;

  if (file.endsWith(".json"))
  {
    // the address already points at a descriptor file, use it as is
  }
  else
  {
    // Bare host keeps the original behaviour: the community repo for GitHub,
    // and a plain file name for a local server.
    if (file.isEmpty() && port == 443)
      file = "/jnthas/clock-club/main/shared";

    file += "/" + name + ".json";
  }

  ClockwiseHttpClient::getInstance()->httpGet(&client, host.c_str(), file.c_str(), port);
  
  DeserializationError error = deserializeJson(doc, client);
  if (error)
  {
    drawSplashScreen(0xC904, "Error! Check logs");

    Serial.print("deserializeJson() failed: ");
    Serial.println(error.c_str());
    client.stop();
    return false;
  }

  //TODO check if json is valid

  Serial.printf("[Canvas] Building clockface '%s' by %s, version %d\n", doc["name"].as<const char *>(), doc["author"].as<const char *>(), doc["version"].as<const uint16_t>());
  client.stop();
  return true;
}
