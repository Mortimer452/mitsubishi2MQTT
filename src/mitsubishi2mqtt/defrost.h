/*
  mitsubishi2mqtt - Mitsubishi Heat Pump to MQTT control for Home Assistant.
  Defrost tracking, decoded from info packets the HeatPump library already
  requests but does not interpret.

  Offsets are into the whole frame, as passed to the packet callback:
    type 0x09: byte 8 = run state flags, byte 9 = actual indoor fan stage
    type 0x03: byte 10 = outdoor air temperature, (value - 128) / 2 in Celsius
  Plain C++ with no Arduino dependencies, so it can be tested on a PC.
*/

#include <stdint.h>

const uint8_t RUN_FLAG_DEFROST = 0x02;
const uint8_t RUN_FLAG_PREHEAT = 0x04; // warming the indoor coil, fan held off
const uint8_t RUN_FLAG_STANDBY = 0x08;

// A gap longer than this is not a defrost cycle, it is mild weather. Dropping it
// also keeps the arithmetic well clear of the 49 day millis() rollover.
const uint32_t DEFROST_MAX_GAP_MS = 24UL * 60UL * 60UL * 1000UL;

struct DefrostTracker {
  bool     runStateSeen    = false; // a 0x09 packet has arrived since boot
  uint8_t  flags           = 0;
  uint8_t  fanStage        = 0;     // 0 is stopped, higher is faster
  bool     outdoorValid    = false; // not every model reports it
  float    outdoorCelsius  = 0;

  // Completed defrosts since boot. One already running at boot is not counted,
  // because its length is unknown.
  uint32_t count           = 0;
  uint32_t totalSeconds    = 0;
  uint32_t lastSeconds     = 0;     // length of the last defrost, valid when count > 0
  bool     gapValid        = false;
  uint32_t gapSeconds      = 0;     // end of one defrost to the start of the next

  uint32_t startMs         = 0;
  bool     startKnown      = false;
  uint32_t endMs           = 0;
  bool     endKnown        = false;

  bool defrosting() const { return (flags & RUN_FLAG_DEFROST) != 0; }

  const char* runState() const {
    if (!runStateSeen)            return "unknown";
    if (flags & RUN_FLAG_DEFROST) return "defrost";
    if (flags & RUN_FLAG_PREHEAT) return "preheat";
    if (flags & RUN_FLAG_STANDBY) return "standby";
    return "normal";
  }

  // Feed every frame received from the unit. Returns true when a value changed.
  bool handlePacket(const uint8_t* packet, unsigned int length, uint32_t now) {
    // Only complete info replies: fc 62 01 30 10 <type> ...
    if (length < 22 || packet[0] != 0xfc || packet[1] != 0x62 || packet[4] != 0x10) return false;
    if (packet[5] == 0x03) return handleOutdoor(packet[10]);
    if (packet[5] == 0x09) return handleRunState(packet[8], packet[9], now);
    return false;
  }

  bool handleOutdoor(uint8_t raw) {
    if (raw <= 1) return false; // no reading
    float celsius = ((int)raw - 128) / 2.0f;
    bool changed = !outdoorValid || celsius != outdoorCelsius;
    outdoorValid   = true;
    outdoorCelsius = celsius;
    return changed;
  }

  bool handleRunState(uint8_t newFlags, uint8_t newFanStage, uint32_t now) {
    bool was = defrosting();
    bool is  = (newFlags & RUN_FLAG_DEFROST) != 0;

    if (endKnown && !was && now - endMs > DEFROST_MAX_GAP_MS) endKnown = false;

    if (is && !was) {
      startKnown = runStateSeen;
      startMs    = now;
      gapValid   = startKnown && endKnown;
      if (gapValid) gapSeconds = (now - endMs) / 1000;
    } else if (!is && was) {
      if (startKnown) {
        lastSeconds   = (now - startMs) / 1000;
        totalSeconds += lastSeconds;
        count++;
      }
      startKnown = false;
      endMs      = now;
      endKnown   = true;
    }

    bool changed = !runStateSeen || newFlags != flags || newFanStage != fanStage;
    runStateSeen = true;
    flags        = newFlags;
    fanStage     = newFanStage;
    return changed;
  }
};
