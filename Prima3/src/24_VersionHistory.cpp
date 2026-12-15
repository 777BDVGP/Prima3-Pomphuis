// =============================================================================
// 24_VersionHistory.cpp — /VersionHistory.txt on the FILES page (1.1.7)
// =============================================================================
// The history of the firmware versions and what they brought, newest first.
// The text lives in the firmware (below); SetupVersionHistory() writes it to
// SPIFFS at start when the file is missing or differs from this firmware's
// text, so after every update FILES -> VersionHistory.txt shows the current
// list.  Deleting the file on FILES is harmless: it is written again at the
// next start.  Same as RainGauge 1.12.2 / Hydro17 2.0.7.
//
// MAINTAIN: with every FW_VERSION bump, add a new block at the TOP of
// VERSION_HISTORY (version, date, one line per change, plain words).
// =============================================================================

#include <Arduino.h>
#include "all_includes.h"

static const char* VH_FILE = "/VersionHistory.txt";

static const char VERSION_HISTORY[] PROGMEM = R"TXT(
1.2.7  (14 Dec 2026)
- HOME on a phone: the descriptions get more room and no longer break in
  the middle of a word; a long value wraps; INSTANT VALUES is above the
  values.

1.2.6  (5 Dec 2026)
- The test box has its own network name (prima3test.local). Before, both
  controllers were called primapomphuis.local, so the mDNS link on ABOUT of
  the pump house controller could open the test box.

1.2.5  (5 Dec 2026)
- General Log: the WiFi lines at start show the local time. Before, they
  were written before the time zone was set and showed 2 hours behind.

1.2.4  (5 Dec 2026)
- The suspend calendar waits for the real time after a start. Before, the
  clock read 1 Jan 1970 (a Thursday) for the first minute, so the Thursday
  suspend was applied and released again, and a Thursday "once" suspend
  could be cleared by mistake.

1.2.3  (5 Dec 2026)
- INSTALL FROM GITHUB no longer loses the WiFi network: the built-in network
  is now written into the saved networks at every start, so the GitHub
  firmware (which has no passwords inside) finds it there. Before, the
  controller came up in the Prima3-Setup hotspot after a GitHub install.
- ABOUT: a long note from GitHub wraps in the Status line instead of
  squeezing the FIRMWARE UPDATE table.

1.2.2  (5 Dec 2026)
- HOME: "Irrigation Suspend Status" is now "Irrigation Today" and gives one
  answer, the same as on SETTINGS: WATERING NOW (zone, until when),
  SUSPENDED (by hand or by the calendar, with the day), NO IRRIGATION
  (rain gauge, with the reason), WATERING ANYWAY (rain gauge says skip but no
  zone follows it) or OK TO WATER with the next zone and time.

1.2.1  (5 Dec 2026)
- Faster back on WiFi after a restart: the controller remembers the access
  point it was on and joins it again directly (well under a second) instead
  of searching all channels. After a power cut, or when that access point is
  weak (below -75 dBm), it still searches for the strongest one.
- ABOUT in the same order as all projects: PC Upload, Network, Memory, Your
  Connection, Firmware Update, Project, then REBOOT. New: YOUR CONNECTION
  (home network or outside), MEMORY (only with the new SETTINGS tick "Show
  Memory on ABOUT"), and the version number under PROJECT.

1.2.0  (3 Dec 2026)
- Home Assistant link (SETTINGS "Home Assistant Link", off by default):
  Home Assistant reads /api/ha every 30 seconds - borehole pump per user
  (pumping now, last run, reason, runs and minutes today), tank level, floats,
  last tank fill (from % to %, how long), filter pump and pressure, irrigation
  (zone running, next zone, last zone, last skip and why), system status.
- Switching from Home Assistant (/api/ha/cmd): borehole pump, each zone,
  suspend irrigation, filter pump, system on / off. Only with the
  "HA Command Key" from SETTINGS; the normal safety rules still apply and
  every command is written in the General Log as "HA: ...".
- SETTINGS and NTFY: the tick box and its value (Rain Gauge IP, NTFY alert
  limits) now sit together in the Value column - no column sticking out on
  the right, also on a phone. Long section headings now wrap, so SETTINGS
  fits a phone screen without scrolling sideways.
- New file HA.json: last runs and today's counters (kept over a restart).

1.1.7  (29 Nov 2026)
- Weak WiFi signal (below -75 dBm for 3 minutes): the controller looks for a
  stronger access point of the same network and moves to it.
- New file VersionHistory.txt on the FILES page (this list); a note on ABOUT
  under CHECK FOR UPDATE.

1.1.6  (29 Nov 2026)
- WiFi page: "Networks in range" drop-down + SCAN AGAIN in the Add a network
  box; picking one fills in the name.

1.1.5  (29 Nov 2026)
- ABOUT: NETWORK block (WiFi network, signal, IP, gateway / subnet, mDNS, MAC);
  firmware, IP and MAC shown only once.
- ABOUT: UPLOAD & INSTALL (.bin file) and RESET ASP removed - firmware only
  from GitHub or a PC; WiFi networks on SETTINGS -> WiFi Networks.

1.1.4  (29 Nov 2026)
- The .local name stays primapomphuis.local (the PC upload service no
  longer restarted it under the System Name).

1.1.3  (28 Nov 2026)
- Zone setting "Respect Rain" renamed "Respect Rain Gauge Recommendation".

1.1.2  (28 Nov 2026)
- Irrigation Log: a "Started:" line for every zone start and a "Skipped:"
  line with the reason (rain gauge / suspended) for every skip.
- SETTINGS rain gauge badge orange when the gauge says skip but no zone
  listens to it.

1.1.1  (24 Nov 2026)
- SETTINGS: "Show PC Upload (OTA) on ABOUT" (default off).
- ABOUT: PROJECT DETAILS table.

1.1.0  (24 Nov 2026)
- WiFi: several saved networks, the strongest in range first, and the
  strongest access point of a mesh network; setup hotspot Prima3-Setup
  (hold BOOT at power-on); WiFi page to add / delete networks.
- ABOUT: FIRMWARE UPDATE - CHECK FOR UPDATE / INSTALL FROM GITHUB.

Before 1.1.0  (March - November 2026)
- Nov 2026: irrigation can follow a Rain Gauge on the network (SETTINGS
  badge); firmware version on ABOUT.
- Sep 2026: moved to the WEMOS S3 Mini board, everything in one loop,
  gateway keepalive (the router never drops the controller).
- Jun 2026: remote pump start / stop / status for another controller,
  midnight reboot fix, low-memory reboot guard.
- May 2026: NTFY phone messages, own WiFi setup page, suspend calendar
  fixes, memory protection, page layout updates.
- Apr 2026: four separate log files with reports, filter pump fixes,
  every reboot cause logged; installed for production on 22 April 2026.
- Mar 2026: first versions - tank, borehole, filter pump, irrigation zones
  and valve configurations, web pages.
)TXT";

// Called once from setup() after WiFi / time.
void SetupVersionHistory(){
	String head = "PRIMA3 POMPHUIS - VERSION HISTORY   (installed: " FW_VERSION ")";
	size_t want = head.length() + 1 + strlen_P(VERSION_HISTORY);
	File fr = SPIFFS.open(VH_FILE, "r");
	if (fr){
		size_t have = fr.size();
		String first = fr.readStringUntil('\n');
		fr.close();
		first.trim();
		if (first == head && have == want) return; // already this exact list
	}
	File fw = SPIFFS.open(VH_FILE, "w");
	if (!fw) return;
	fw.print(head);
	fw.print("\n");
	fw.print(FPSTR(VERSION_HISTORY));
	fw.close();
}
