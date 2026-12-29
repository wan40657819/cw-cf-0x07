#pragma once

#include <Arduino.h>

#include <Adafruit_GFX.h>
#include <Locator.h>
#include <ArduinoJson.h>
#include <vector>
#include <CWPreferences.h>
#include <StatusController.h>

// Commons
#include "IClockface.h"
#include "Icons.h"
#include "picopixel.h"
#include "fonts/atari.h"
#include "fonts/hour8pt7b.h"
#include "fonts/minute7pt7b.h"
#include "PNGRender.h"
#include "CustomSprite.h"
#include "CWHttpClient.h"
#include <CWWeather.h>

#define CLOCKFACE_NAME "cw-cf-0x07"

const uint8_t CW_ICON_CANVAS[] PROGMEM = { 
	0x00, 0x0e, 0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 
	0x00, 0x3f, 0x80, 0x00, 0x00, 0x40, 0x40, 0x00, 0x1f, 0xc0, 0x7f, 0x00, 0x20, 0x3f, 0x80, 0x80, 
	0x20, 0x00, 0x00, 0x80, 0x20, 0x00, 0x00, 0x80, 0x20, 0x00, 0x00, 0x80, 0x20, 0x00, 0x00, 0x80, 
	0x20, 0x00, 0x00, 0x80, 0x20, 0x00, 0x00, 0x80, 0x20, 0x00, 0x00, 0x80, 0x20, 0x00, 0x00, 0x80, 
	0x20, 0x00, 0x00, 0x80, 0x7f, 0xff, 0xff, 0xc0, 0x80, 0x00, 0x00, 0x20, 0x7f, 0xff, 0xff, 0xc0, 
	0x0e, 0x1f, 0x0e, 0x00, 0x0e, 0x1f, 0x0e, 0x00, 0x1f, 0xff, 0xff, 0x00, 0x1e, 0x1f, 0x0f, 0x00, 
	0x3f, 0xff, 0xff, 0x80, 0x3c, 0x1f, 0x07, 0x80, 0x3c, 0x1f, 0x07, 0x80, 0x18, 0x0e, 0x03, 0x00
};

class Clockface : public IClockface
{
private:
  Adafruit_GFX *_display;
  CWDateTime *_dateTime;
  uint16_t delay;

  // Dynamic elements: text templates carrying {variable} placeholders and
  // state-mapped images. The face never knows the domain — it substitutes
  // values the cw-commons provider exposes (weather, tempC, tempF) and redraws
  // them when the provider's generation changes.
  struct DynElement
  {
    uint8_t kind;                 // 0 text, 1 image
    int16_t x, y;
    uint16_t fg, bg;
    String font;
    String content;               // text: template; image: unused
    String var;                   // image: context key to map
    JsonVariantConst map;         // image: value -> base64 PNG
    String fallback;              // image: PNG when the value is not in the map
    int16_t lastX = 0, lastY = 0, lastW = 0, lastH = 0;
  };

  void setFont(const char *fontName);
  bool deserializeDefinition();
  void clockfaceSetup();
  void clockfaceLoop();
  void renderElements(JsonArrayConst elements);
  void renderText(String text, JsonVariantConst value);
  void addDynText(JsonVariantConst value);
  void addDynImage(JsonVariantConst value);
  void redrawDynamic();
  void drawDynText(DynElement &d, const String &s);
  void drawDynImage(DynElement &d, const String &weather, const String &tc, const String &tf);
  void loadNightConfig();
  bool isNightNow();
  void maybeSwitchFace();
  void createSprites();
  void refreshDateTime();
  void drawSplashScreen(uint16_t color, const char *msg);
  void handleSpriteAnimation(std::shared_ptr<CustomSprite> &sprite);
  void handleSpriteMovement(std::shared_ptr<CustomSprite> &sprite);

  std::vector<std::shared_ptr<CustomSprite>> sprites;
  std::vector<DynElement> dyn;
  uint32_t _dynGen = 0;           // provider generation already drawn

  // night face: a second description file shown when it is dark
  String _activeFile;                // canvasFile, or nightFile when active
  String _nightFile;
  uint8_t _nightMode = 0;            // 0 by hours, 1 by is_day
  uint8_t _nightStart = 19, _nightEnd = 7;
  bool _nightActive = false;
  bool _nightUsable = false;          // nightFile set and different from canvasFile
  uint32_t _nightCheckedAt = 0;

public:
  Clockface(Adafruit_GFX *display);
  void setup(CWDateTime *dateTime);
  void update();
  bool reload();
};