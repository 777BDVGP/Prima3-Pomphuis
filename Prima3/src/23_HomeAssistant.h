#pragma once

// =============================================================================
// 23_HomeAssistant.h — Home Assistant link (REST), FW 1.2.0
// =============================================================================
// Same idea as the Rain Gauge (RainGauge_PIO 23_SensorApi.cpp): Home Assistant
// polls a read-only JSON address and keeps the history itself.  Added here:
// on/off switching from HA, protected by a key set on SETTINGS.
//
//   GET  /api/ha       JSON snapshot (built every 2 s in loop(), copied out by
//                      the web task under a lock — the web task never reads the
//                      live objects, which matters on the dual-core S3)
//   POST /api/ha/cmd   form fields  key=<HA key>&cmd=<pump|zone|suspend|filter|system>
//                                   &on=<1|0>[&zone=<1..9>]
//                      Queued (1 slot) and carried out in loop() by MaintainHA()
//                      with the same rules as the web buttons; logged in the
//                      General Log as "HA: ...".
//
// SETTINGS "Home Assistant" off (default) -> both answer 404.
// "HA Command Key" none (default) or empty -> /api/ha works, every command is
// refused (403).  "none" because the page framework draws no box for "".
//
// "Last run" values: Home Assistant only sees what it reads every 30 s, so a
// short pump run between two reads would be missed.  MaintainHA() therefore
// keeps the last run of each pump user, tank fill and irrigation zone, plus
// today's counters, and saves them in /HA.json (survives the 00:13 reboot).
// =============================================================================

	inline String StrHAFile = F("/HA.json");

	// One pump user (User 2 = this house, IIDX_ME_PUMP_BH; User 1 = IIDX_OTHER_PUMP_HB)
	struct HAPumpUser {
		bool          on        = false;   // pumping now
		unsigned long startMs   = 0;       // millis() at start of the current run
		String        since     = "";      // "YYYY-MM-DD HH:MM" start of the current run
		String        why       = "";      // reason of the current run (User 2 only)
		String        lastStart = "";      // last finished run
		uint32_t      lastSec   = 0;
		String        lastWhy   = "";
		uint16_t      runsToday = 0;
		uint32_t      secToday  = 0;       // finished runs today (current run added when reported)
	};

	struct HAState {
		HAPumpUser u[2];                   // [0] = User 2 (this house), [1] = User 1

		// Tank fill (BoreholeStartedByTank)
		bool          fillOn       = false;
		unsigned long fillStartMs  = 0;
		int           fillFromNow  = 0;
		String        fillLastStart = "";
		uint32_t      fillLastSec  = 0;
		int           fillFrom     = -1;
		int           fillTo       = -1;
		uint16_t      fillsToday   = 0;

		// Irrigation (IrriActivityLine)
		int           irriLine      = -1;
		unsigned long irriStartMs   = 0;
		String        irriSince     = "";
		String        irriLastZone  = "";
		String        irriLastStart = "";
		uint32_t      irriLastSec   = 0;
		uint16_t      irriToday     = 0;
		String        lastSkip      = "";
		String        lastSkipAt    = "";

		String        today         = "";   // date the "today" counters belong to
	};

	inline HAState HA;

	// JSON snapshot for the web task (PSRAM)
	inline constexpr size_t HA_JSON_SIZE = 4096;
	inline char*        HAJson    = nullptr;
	inline size_t       HAJsonLen = 0;
	inline portMUX_TYPE HAMux     = portMUX_INITIALIZER_UNLOCKED;

	// One queued command from /api/ha/cmd
	struct HACmd { char cmd[10]; int on; int zone; };
	inline volatile bool HACmdPending = false;
	inline HACmd         HACmdSlot;
