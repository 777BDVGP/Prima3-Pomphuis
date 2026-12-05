// =============================================================================
// 23_HomeAssistant.cpp — Home Assistant link (REST + switching), FW 1.2.0
// =============================================================================
// See 23_HomeAssistant.h for the design.  Setup guide: ../HOME_ASSISTANT.md.
// =============================================================================

#include "all_includes.h"

static char*  haWork = nullptr;   // build buffer (loop only)
static size_t haPos  = 0;
static bool   haFirst = true;     // no comma before the first key of an object

static bool haTimeOk() { return time(nullptr) > 1700000000; }

// A key is set when it is not empty and not "none" (the SETTINGS default).
static bool haKeySet() { return Params->HAKey.length() > 0 && !Params->HAKey.equalsIgnoreCase("none"); }

// ── Tiny JSON writer into haWork ─────────────────────────────────────────────
static void hw(const char* s) {
	size_t n = strlen(s);
	if (haPos + n < HA_JSON_SIZE - 1) { memcpy(haWork + haPos, s, n); haPos += n; haWork[haPos] = 0; }
}
static void hwEsc(const String& s) {
	hw("\"");
	for (size_t i = 0; i < s.length(); i++) {
		char c = s[i], b[3] = {c, 0, 0};
		if (c == '"' || c == '\\') { b[0] = '\\'; b[1] = c; }
		else if ((uint8_t)c < 0x20) b[0] = ' ';
		hw(b);
	}
	hw("\"");
}
static void hKey(const char* k) { if (!haFirst) hw(","); haFirst = false; hw("\""); hw(k); hw("\":"); }
static void hOpen(const char* k, char br) { hKey(k); char b[2] = {br, 0}; hw(b); haFirst = true; }
static void hClose(char br) { char b[2] = {br, 0}; hw(b); haFirst = false; }
static void hStr(const char* k, const String& v) { hKey(k); if (v.length()) hwEsc(v); else hw("null"); }
static void hBool(const char* k, bool v) { hKey(k); hw(v ? "true" : "false"); }
static void hInt(const char* k, long v) { hKey(k); char b[16]; snprintf(b, sizeof b, "%ld", v); hw(b); }
static void hMin(const char* k, uint32_t sec) { hKey(k); char b[16]; snprintf(b, sizeof b, "%.1f", sec / 60.0f); hw(b); }
static void hIntOrNull(const char* k, long v, bool ok) { if (ok) hInt(k, v); else { hKey(k); hw("null"); } }

// =============================================================================
// /HA.json — last runs + today's counters
// =============================================================================
static void HASave() {
	DynamicJsonDocument d(2048);
	d["today"] = HA.today;
	for (int i = 0; i < 2; i++) {
		JsonObject o = d.createNestedObject(i == 0 ? "u2" : "u1");
		o["ls"] = HA.u[i].lastStart; o["lsec"] = HA.u[i].lastSec; o["lw"] = HA.u[i].lastWhy;
		o["rt"] = HA.u[i].runsToday; o["st"] = HA.u[i].secToday;
	}
	d["fls"] = HA.fillLastStart; d["flsec"] = HA.fillLastSec; d["ff"] = HA.fillFrom; d["ft"] = HA.fillTo; d["fd"] = HA.fillsToday;
	d["ilz"] = HA.irriLastZone; d["ils"] = HA.irriLastStart; d["ilsec"] = HA.irriLastSec; d["id"] = HA.irriToday;
	d["sk"] = HA.lastSkip; d["ska"] = HA.lastSkipAt;
	File f = SPIFFS.open(StrHAFile, "w");
	if (f) { serializeJson(d, f); f.close(); }
}

static void HALoad() {
	File f = SPIFFS.open(StrHAFile, "r");
	if (!f) return;
	DynamicJsonDocument d(2048);
	if (deserializeJson(d, f)) { f.close(); return; }
	f.close();
	HA.today = d["today"] | "";
	for (int i = 0; i < 2; i++) {
		JsonObject o = d[i == 0 ? "u2" : "u1"];
		if (o.isNull()) continue;
		HA.u[i].lastStart = o["ls"] | ""; HA.u[i].lastSec = o["lsec"] | 0; HA.u[i].lastWhy = o["lw"] | "";
		HA.u[i].runsToday = o["rt"] | 0;  HA.u[i].secToday = o["st"] | 0;
	}
	HA.fillLastStart = d["fls"] | ""; HA.fillLastSec = d["flsec"] | 0; HA.fillFrom = d["ff"] | -1; HA.fillTo = d["ft"] | -1; HA.fillsToday = d["fd"] | 0;
	HA.irriLastZone = d["ilz"] | ""; HA.irriLastStart = d["ils"] | ""; HA.irriLastSec = d["ilsec"] | 0; HA.irriToday = d["id"] | 0;
	HA.lastSkip = d["sk"] | ""; HA.lastSkipAt = d["ska"] | "";
}

// Called from SaveIrrigationReport() (10_Reports.cpp) — keeps the last skip reason.
void HA_NoteIrrigation(const String& entry) {
	if (entry.startsWith("Skipped: ")) {
		HA.lastSkip   = entry.substring(9);
		HA.lastSkipAt = GetCurrentDateAndTime();
		HASave();
	}
}

static String zoneName(int x) {
	return (x >= 0 && x < IRRIGATE_SELECTIONS) ? IrriObject->Selection[x].SelectDescription : String("");
}

// =============================================================================
// Tracker — called every 1 s from MaintainHA()
// =============================================================================
static void HATrack() {
	if (!haTimeOk()) return;
	String nowDT = GetCurrentDateAndTime();
	String day   = nowDT.substring(0, 10);
	bool dirty = false;

	if (HA.today != day) {   // new day (or first start ever): reset today's counters
		HA.today = day;
		for (int i = 0; i < 2; i++) { HA.u[i].runsToday = 0; HA.u[i].secToday = 0; }
		HA.fillsToday = 0; HA.irriToday = 0;
		dirty = true;
	}

	// Pump users
	bool inNow[2] = { InPort[IIDX_ME_PUMP_BH].Input, InPort[IIDX_OTHER_PUMP_HB].Input };
	for (int i = 0; i < 2; i++) {
		HAPumpUser& p = HA.u[i];
		if (inNow[i] && !p.on) {
			p.on = true; p.startMs = millis(); p.since = nowDT;
			if (i == 0) {
				if      (BoreholeStartedByTank) p.why = "Tank fill";
				else if (IrriActivityLine >= 0) p.why = "Irrigation: " + zoneName(IrriActivityLine);
				else if (RemoteControlActive)   p.why = "Remote";
				else if (MANUAL_STARTED)        p.why = "Manual";
				else                            p.why = "Other";
			}
		} else if (!inNow[i] && p.on) {
			uint32_t s = (millis() - p.startMs) / 1000;
			p.on = false; p.lastStart = p.since; p.lastSec = s; p.lastWhy = p.why;
			p.runsToday++; p.secToday += s; p.since = ""; p.why = "";
			dirty = true;
		}
	}

	// Tank fill
	static String fillSince = "";
	if (BoreholeStartedByTank && !HA.fillOn) {
		HA.fillOn = true; HA.fillStartMs = millis(); HA.fillFromNow = TankWaterLevel->getValue(); fillSince = nowDT;
	} else if (!BoreholeStartedByTank && HA.fillOn) {
		HA.fillOn = false;
		HA.fillLastStart = fillSince;
		HA.fillLastSec   = (millis() - HA.fillStartMs) / 1000;
		HA.fillFrom = HA.fillFromNow; HA.fillTo = TankWaterLevel->getValue();
		HA.fillsToday++; dirty = true;
	}

	// Irrigation zone
	if (IrriActivityLine != HA.irriLine) {
		if (HA.irriLine >= 0) {   // previous zone finished
			HA.irriLastZone  = zoneName(HA.irriLine);
			HA.irriLastStart = HA.irriSince;
			HA.irriLastSec   = (millis() - HA.irriStartMs) / 1000;
			HA.irriToday++; dirty = true;
		}
		HA.irriLine = IrriActivityLine;
		if (HA.irriLine >= 0) { HA.irriStartMs = millis(); HA.irriSince = nowDT; }
	}

	if (dirty) HASave();
}

// =============================================================================
// JSON snapshot — built every 2 s in loop(), copied under HAMux
// =============================================================================
static void HABuild() {
	haPos = 0; haWork[0] = 0; haFirst = true;
	bool tOk = haTimeOk();
	hw("{");
	hStr("version", FW_VERSION);
	hInt("uptime_s", (long)(esp_timer_get_time() / 1000000LL));
	hInt("rssi", WiFi.RSSI());
	hInt("heap_free", ESP.getFreeHeap());
	hStr("time", tOk ? GetCurrentDateAndTime() : String(""));

	hBool("system_on", NORMAL_OPERATION);
	hBool("borehole_enabled", TankWaterLevel->BoreholOperation == TANK_BORHOLE_ENABLE);
	hBool("borehole_relay", OutPort[OIDX_BOREHOLE].OUTStat);
	hBool("manual_pump", MANUAL_STARTED);

	for (int i = 0; i < 2; i++) {
		HAPumpUser& p = HA.u[i];
		uint32_t cur = p.on ? (millis() - p.startMs) / 1000 : 0;
		hOpen(i == 0 ? "user2" : "user1", '{');
		hStr("name", i == 0 ? TankWaterLevel->User_2 : TankWaterLevel->User_1);
		hBool("pumping", p.on);
		hStr("since", p.since);
		hMin("running_min", cur);
		if (i == 0) hStr("reason", p.why);
		hStr("last_start", p.lastStart);
		hMin("last_min", p.lastSec);
		if (i == 0) hStr("last_reason", p.lastWhy);
		hInt("runs_today", p.runsToday + (p.on ? 1 : 0));
		hMin("min_today", p.secToday + cur);
		hClose('}');
	}

	hOpen("tank", '{');
	hInt("level_pct", TankWaterLevel->getValue());
	hBool("float_full", InPort[IIDX_TANK_FULL].Input);
	hBool("float_low",  InPort[IIDX_TANK_LOW].Input);
	hBool("filling", HA.fillOn);
	hMin("filling_min", HA.fillOn ? (millis() - HA.fillStartMs) / 1000 : 0);
	hStr("last_fill_start", HA.fillLastStart);
	hMin("last_fill_min", HA.fillLastSec);
	hIntOrNull("last_fill_from_pct", HA.fillFrom, HA.fillFrom >= 0);
	hIntOrNull("last_fill_to_pct",   HA.fillTo,   HA.fillTo >= 0);
	hInt("fills_today", HA.fillsToday);
	hClose('}');

	hOpen("filter", '{');
	hBool("on", OutPort[OIDX_FILTER_PUMP_RELAY].OUTStat);
	hInt("pressure_kpa", FilterSensor->getValue());
	hBool("backwash_warning", FilterSensor->FilterPressureExceeded);
	hClose('}');

	// Irrigation + next scheduled zone
	int nextZ = -1; String nextAt = "";
	for (int x = 0; x < IRRIGATE_SELECTIONS; x++) {
		if (IrriObject->Selection[x].Status == IRRI_STATUS_ACTIVE &&
		    IrriObject->Selection[x].OperMode == IRRI_MODE_SHEDULE &&
		    SheduleObject->IrrigateShedule[x].ShedStat == SHED_STATUS_DEACTIVE) {
			String at = GetScheduledDateAndTime(x);
			if (nextZ < 0 || at < nextAt) { nextZ = x; nextAt = at; }
		}
	}
	int run = IrriActivityLine;
	hOpen("irrigation", '{');
	hBool("suspended", SUSPEND_IRRI);
	hBool("rain_ok", RAIN_OK_DO_IRRI);
	hStr("zone_running", zoneName(run));
	hStr("ends", run >= 0 ? SheduleObject->IrrigateShedule[run].StopDateTime : String(""));
	hStr("next_zone", zoneName(nextZ));
	hStr("next_at", nextAt);
	hStr("last_zone", HA.irriLastZone);
	hStr("last_start", HA.irriLastStart);
	hMin("last_min", HA.irriLastSec);
	hInt("runs_today", HA.irriToday);
	hStr("last_skip", HA.lastSkip);
	hStr("last_skip_at", HA.lastSkipAt);
	hOpen("zones", '[');
	for (int x = 0; x < IRRIGATE_SELECTIONS; x++) {
		if (!haFirst) hw(",");
		hw("{"); haFirst = true;
		hInt("n", x + 1);
		hStr("name", IrriObject->Selection[x].SelectDescription);
		hBool("active", IrriObject->Selection[x].Status == IRRI_STATUS_ACTIVE);
		const String& st = SheduleObject->IrrigateShedule[x].ShedStat;
		hBool("running", st == SHED_STATUS_ACTIVE);
		hBool("queued",  st == SHED_STATUS_SCHEDULED);
		hClose('}');
	}
	hClose(']');
	hClose('}');

	hBool("commands", haKeySet());
	hw("}");

	portENTER_CRITICAL(&HAMux);
	memcpy(HAJson, haWork, haPos + 1);
	HAJsonLen = haPos;
	portEXIT_CRITICAL(&HAMux);
}

// =============================================================================
// Commands — carried out in loop() with the same rules as the web buttons
// =============================================================================
static String HADo(const HACmd& c) {
	bool on = c.on != 0;
	String what = String(c.cmd) + (c.zone > 0 ? " " + String(c.zone) : "") + (on ? " ON" : " OFF");

	if (!strcmp(c.cmd, "pump")) {
		if (on) {
			if (MANUAL_STARTED)          return what + " - already on";
			if (!NORMAL_OPERATION)       return what + " - refused: system disabled";
			MANUAL_STARTED = true;
			InPort[IIDX_MAN_START_STOP].Input  = true;
			InPort[IIDX_MAN_START_STOP].Status = true;
			ManualStartMs = millis();
		} else {
			MANUAL_STARTED = false;
			InPort[IIDX_MAN_START_STOP].Input  = false;
			InPort[IIDX_MAN_START_STOP].Status = false;
		}
		return what;
	}
	if (!strcmp(c.cmd, "zone")) {
		int x = c.zone - 1;
		if (x < 0 || x >= IRRIGATE_SELECTIONS) return what + " - refused: no such zone";
		const String& st = SheduleObject->IrrigateShedule[x].ShedStat;
		if (on) {
			if (!NORMAL_OPERATION)  return what + " - refused: system disabled";
			if (SUSPEND_IRRI)       return what + " - refused: irrigation suspended";
			if (IrriObject->Selection[x].Status != IRRI_STATUS_ACTIVE) return what + " - refused: zone not active";
			if (st != SHED_STATUS_DEACTIVE) return what + " - already queued or running";
			SetupIrrigateShedule(x, SHED_TYPE_MANUAL);
		} else {
			if (st == SHED_STATUS_DEACTIVE) return what + " - already off";
			SheduleObject->IrrigateShedule[x].ManualStop = true;
		}
		return what;
	}
	if (!strcmp(c.cmd, "suspend")) {
		SUSPEND_IRRI = on;
		if (!on) CalendarSuspendActive = false;
		return what;
	}
	if (!strcmp(c.cmd, "filter")) {
		if (on) {
			if (OutPort[OIDX_FILTER_PUMP_RELAY].OUTStat) return what + " - already on";
			FILTER_ON = true;
			activateTimer(TIM_TANK_ON_DELAY);
			FilterOnStartMs = millis();
			SaveTankFilterReport("Filter ON - Home Assistant");
			digitalWrite(OutPort[OIDX_FILTER_PUMP_RELAY].Port, HIGH);
			OutPort[OIDX_FILTER_PUMP_RELAY].OUTStat = HIGH;
		} else {
			if (OutPort[OIDX_BOREHOLE].OUTStat) return what + " - refused: borehole running";
			FILTER_ON = false;
			deactivateTimer(TIM_TANK_ON_DELAY);
			SaveTankFilterReport("Filter OFF - Home Assistant Dur: " + fmtDur((millis() - FilterOnStartMs) / 1000));
			digitalWrite(OutPort[OIDX_FILTER_PUMP_RELAY].Port, LOW);
			OutPort[OIDX_FILTER_PUMP_RELAY].OUTStat = LOW;
		}
		return what;
	}
	if (!strcmp(c.cmd, "system")) {
		if (on) {
			if (NORMAL_OPERATION) return what + " - already on";
			NORMAL_OPERATION = true;
			ElecValves->SwitchValveConfig(CONFIG_DEF, VALVE_OPEN);
		} else {
			if (IrriActivityLine >= 0)  return what + " - refused: irrigation busy";
			if (BoreholeStartedByTank)  return what + " - refused: tank fill busy";
			if (MANUAL_STARTED)         return what + " - refused: manual borehole busy";
			NORMAL_OPERATION = false;
		}
		return what;
	}
	return what + " - unknown command";
}

// =============================================================================
// Web handlers (async_tcp task) — copy out / queue only
// =============================================================================
void handleApiHA(AsyncWebServerRequest *request) {
	if (!Params->HAEnable || !HAJson) { request->send(404, "text/plain", "Home Assistant link is off (SETTINGS)"); return; }
	// Copy into a PSRAM snapshot (allocated outside the lock), then stream it —
	// same way as sendHtmlPage() in 12_Settings.h.
	char* raw = (char*)ps_malloc(HA_JSON_SIZE);
	if (!raw) { request->send(503); return; }
	portENTER_CRITICAL(&HAMux);
	size_t len = HAJsonLen;
	memcpy(raw, HAJson, len);
	portEXIT_CRITICAL(&HAMux);
	auto snap = std::shared_ptr<char>(raw, [](char* q){ free(q); });
	AsyncWebServerResponse* r = request->beginResponse("application/json", len,
		[snap, len](uint8_t* buf, size_t maxLen, size_t index) -> size_t {
			size_t rem = len - index; if (!rem) return 0;
			size_t n = rem < maxLen ? rem : maxLen;
			memcpy(buf, snap.get() + index, n);
			return n;
		});
	r->addHeader("Cache-Control", "no-store");
	request->send(r);
}

void handleApiHACmd(AsyncWebServerRequest *request) {
	if (!Params->HAEnable) { request->send(404, "text/plain", "Home Assistant link is off (SETTINGS)"); return; }
	auto p = [&](const char* n) -> String {
		if (request->hasParam(n, true))  return request->getParam(n, true)->value();
		if (request->hasParam(n, false)) return request->getParam(n, false)->value();
		return String("");
	};
	String key = p("key"), cmd = p("cmd"), on = p("on"), zone = p("zone");
	if (!haKeySet() || key != Params->HAKey) { request->send(403, "text/plain", "Wrong or no key"); return; }
	if (cmd != "pump" && cmd != "zone" && cmd != "suspend" && cmd != "filter" && cmd != "system") {
		request->send(400, "text/plain", "Unknown cmd"); return;
	}
	if (HACmdPending) { request->send(429, "text/plain", "Busy - try again"); return; }
	strlcpy(HACmdSlot.cmd, cmd.c_str(), sizeof HACmdSlot.cmd);
	HACmdSlot.on   = (on == "1" || on == "true" || on == "on") ? 1 : 0;
	HACmdSlot.zone = zone.toInt();
	HACmdPending = true;   // read by loop(); the slot is not touched again until it is cleared
	request->send(200, "application/json", "{\"ok\":true}");
}

// =============================================================================
// Setup + loop
// =============================================================================
void SetupHA() {
	HAJson = (char*)ps_malloc(HA_JSON_SIZE);
	haWork = (char*)ps_malloc(HA_JSON_SIZE);
	if (HAJson) { strcpy(HAJson, "{}"); HAJsonLen = 2; }
	HALoad();
}

void MaintainHA() {   // every 10 ms from loop()
	if (!HAJson || !haWork) return;

	if (HACmdPending) {
		HACmd c;
		memcpy(&c, (const void*)&HACmdSlot, sizeof c);
		HACmdPending = false;
		SaveGenReport("HA: " + HADo(c));
	}

	static uint32_t t1 = 0, t2 = 0;
	uint32_t now = millis();
	if (now - t1 >= 1000) { t1 = now; HATrack(); }
	if (Params->HAEnable && now - t2 >= 2000) { t2 = now; HABuild(); }
}
