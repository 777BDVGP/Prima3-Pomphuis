// =============================================================================
// 17_RainGauge.cpp — RAIN_OK_DO_IRRI from the RainGauge_PIO unit
// =============================================================================
// See 17_RainGauge.h.
// =============================================================================

#include <Arduino.h>
#include "all_includes.h"

// =============================================================================
// RainGaugeTask — permanent FreeRTOS task (Core 0, priority 1)
// Blocks on RainGaugeReqQueue; for each request GETs <url>api/irrigate and
// posts the parsed result to RainGaugeResQueue.  No SPIFFS, no globals.
// =============================================================================
void RainGaugeTask(void *pvParameters)
{
	RainGaugeReq req;
	for (;;)
	{
		if (xQueueReceive(RainGaugeReqQueue, &req, portMAX_DELAY) != pdTRUE) continue;

		RainGaugeRes res;
		memset(&res, 0, sizeof(res));
		res.irrigate = true;

		WiFiClient client;
		HTTPClient http;
		http.setConnectTimeout(RG_HTTP_TIMEOUT);
		http.setTimeout(RG_HTTP_TIMEOUT);
		if (http.begin(client, String(req.url) + "api/irrigate"))
		{
			res.httpCode = http.GET();
			if (res.httpCode == 200)
			{
				StaticJsonDocument<512> doc;
				if (!deserializeJson(doc, http.getString()) && doc["irrigate"].is<bool>())
				{
					res.ok       = true;
					res.irrigate = doc["irrigate"].as<bool>();
					res.sim      = doc["sim"] | false;
					strlcpy(res.reason, doc["reason"] | "", sizeof(res.reason));
				}
				else
				{
					strlcpy(res.reason, "bad reply (not a rain gauge answer)", sizeof(res.reason));
				}
			}
			http.end();
		}
		xQueueOverwrite(RainGaugeResQueue, &res);
	}
}

// SetupRainGauge — creates the queues and launches RainGaugeTask.
// Called from setup() after WiFi connects.
void SetupRainGauge() {
	RainGaugeReqQueue = xQueueCreate(1, sizeof(RainGaugeReq));
	RainGaugeResQueue = xQueueCreate(1, sizeof(RainGaugeRes));
	BaseType_t res = xTaskCreatePinnedToCore(RainGaugeTask, "RainGaugeTask", 6144, NULL, 1, &RainGaugeTaskHandle, 0);
	if (res == pdPASS) DEBUG_PRINTLN(F("RainGaugeTask created OK"));
	else               DEBUG_PRINTLN(F("RainGaugeTask creation FAILED"));
}

// "Irrigation Today" - ONE answer for HOME and SETTINGS (1.2.2).  First match wins:
//   watering now (green) -> suspended by hand / Home Assistant (yellow) ->
//   suspended by the calendar (yellow) -> rain gauge skip, zones follow it (red) ->
//   rain gauge skip, no zone follows it (orange) -> OK to water + next zone (green).
static String whenText(const String& dt){            // "YYYY-MM-DD HH:MM" -> "today 10:00"
	if (dt.length() < 16) return dt;
	String d = dt.substring(0, 10), t = dt.substring(11, 16);
	if (d == GetCurrentDate(0)) return "today " + t;
	if (d == GetCurrentDate(1)) return "tomorrow " + t;
	return d.substring(8, 10) + "-" + d.substring(5, 7) + " " + t;
}

String IrrigationTodayText(String& style){
	if (!IrriObject || !SheduleObject || !DaysSuspend || !Params){ style = ATT_WHITE; return "-"; }
	int run = IrriActivityLine;
	if (run >= 0 && run < IRRIGATE_SELECTIONS){
		style = ATT_GREEN;
		String until = SheduleObject->IrrigateShedule[run].StopDateTime;
		return "WATERING NOW - " + IrriObject->Selection[run].SelectDescription +
		       (until.length() >= 16 ? " until " + until.substring(11, 16) : String(""));
	}
	if (SUSPEND_IRRI){
		style = ATT_YELLOW;
		if (CalendarSuspendActive){
			int wd = WeekDay - 1;
			String day = (wd >= 0 && wd < 7) ? DaysSuspend->SuspendingDay[wd].Day : String("");
			return "SUSPENDED - calendar" + (day.length() ? " (" + day + ")" : String(""));
		}
		return "SUSPENDED - by hand (RESUME on IRRIGATION)";
	}
	if (Params->RainGaugeEnable && !RAIN_OK_DO_IRRI){
		String why = RainGaugeReason;                      // "Skip - soil still has water: 10.9 of 12.0 mm used"
		if (why.startsWith("Skip - ")) why = why.substring(7);
		int c = why.indexOf(':'); if (c > 0) why = why.substring(0, c);
		if (AnyZoneRespectsRain()){
			style = ATT_RED;
			return "NO IRRIGATION - rain gauge" + (why.length() ? ": " + why : String(""));
		}
		style = ATT_ORANGE;
		return "WATERING ANYWAY - no zone follows the rain gauge";
	}
	style = ATT_GREEN;
	int nextZ = -1; String nextAt = "";
	for (int x = 0; x < IRRIGATE_SELECTIONS; x++){
		if (IrriObject->Selection[x].Status   == IRRI_STATUS_ACTIVE &&
		    IrriObject->Selection[x].OperMode == IRRI_MODE_SHEDULE &&
		    SheduleObject->IrrigateShedule[x].ShedStat == SHED_STATUS_DEACTIVE){
			String at = GetScheduledDateAndTime(x);
			if (nextZ < 0 || at < nextAt){ nextZ = x; nextAt = at; }
		}
	}
	String s = Params->RainGaugeEnable ? "OK TO WATER" : "OK TO WATER (rain gauge off)";
	if (nextZ >= 0) s += " - next " + IrriObject->Selection[nextZ].SelectDescription + " " + whenText(nextAt);
	return s;
}

// True when at least one active, scheduled zone has "Respect Rain Gauge Recommendation = Yes" —
// only those zones are skipped when the gauge says so.
bool AnyZoneRespectsRain(){
	for (int x = 0; x < IRRIGATE_SELECTIONS; x++){
		if (IrriObject->Selection[x].Status          == IRRI_STATUS_ACTIVE &&
		    IrriObject->Selection[x].OperMode        == IRRI_MODE_SHEDULE &&
		    IrriObject->Selection[x].RespectRainfail == IRRI_RESP_RAIN_YES) return true;
	}
	return false;
}

// "192.168.1.124" / "http://192.168.1.124" -> "http://192.168.1.124/"
static String normaliseUrl(String url){
	url.trim();
	if (url.length() == 0) return url;
	if (!url.startsWith("http://")) url = "http://" + url;
	if (!url.endsWith("/"))         url += "/";
	return url;
}

// =============================================================================
// MaintainRainGauge  (called every 10 ms from loop())
// Owns RAIN_OK_DO_IRRI: true when the feature is off; otherwise the gauge's
// latest answer (with the stale fall-back described in 17_RainGauge.h).
// =============================================================================
void MaintainRainGauge()
{
	static uint32_t lastPollMs = 0;
	static uint32_t lastGoodMs = 0;     // 0 = no good answer yet
	static bool     lastOk     = true;  // for logging only the change ok <-> failed
	static int      lastLogged = -1;    // last logged answer (-1 none, 0 skip, 1 irrigate)

	// Badge on the Settings page: green = Prima3 may irrigate, red = skip today,
	// orange = the gauge says skip but no active scheduled zone has
	// "Respect Rain Gauge Recommendation = Yes", so the zones water anyway (seen 2026-11-28).
	// 1.2.2: the same text as "Irrigation Today" on HOME (IrrigationTodayText).
	RainGaugeBadge = IrrigationTodayText(RainGaugeBadgeStyle);

	if (!Params->RainGaugeEnable || RainGaugeReqQueue == NULL)
	{
		RAIN_OK_DO_IRRI = true;
		RainGaugeStatus = "Not active - irrigating as normal";
		lastPollMs = lastGoodMs = 0;
		lastOk     = true;
		lastLogged = -1;
		return;
	}

	// ── Request a poll: at once after enable / Settings save, then hourly.
	if (RainGaugePollNow || lastPollMs == 0 || millis() - lastPollMs >= RG_POLL_MS)
	{
		String url = normaliseUrl(Params->RainGaugeURL);
		if (url.length() > 0 && WiFi.status() == WL_CONNECTED)
		{
			RainGaugeReq req;
			strlcpy(req.url, url.c_str(), sizeof(req.url));
			xQueueOverwrite(RainGaugeReqQueue, &req);
			if (lastGoodMs == 0) RainGaugeStatus = "Asking " + url + " ...";
		}
		else if (url.length() == 0)
		{
			RainGaugeStatus = "Rain Gauge IP is empty - irrigating as normal";
			RAIN_OK_DO_IRRI = true;
		}
		RainGaugePollNow = false;
		lastPollMs = millis() | 1;
	}

	// ── Apply a result from the task.
	RainGaugeRes res;
	if (xQueueReceive(RainGaugeResQueue, &res, 0) != pdTRUE) return;

	String at = GetCurrentTime();
	if (res.ok)
	{
		RAIN_OK_DO_IRRI = res.irrigate;
		RainGaugeReason = res.reason;
		lastGoodMs = millis();
		RainGaugeStatus = String(res.irrigate ? "IRRIGATE" : "SKIP TODAY") + " - " + res.reason +
		                  (res.sim ? "  [GAUGE IN SIMULATION]" : "") + "  (read " + at + ")";
		if (!lastOk) SaveGenReport F("Rain gauge reachable again");
		if ((int)res.irrigate != lastLogged)
		{
			SaveGenReport(String("Rain gauge: ") + (res.irrigate ? "irrigate" : "skip irrigation") + " - " + res.reason);
			lastLogged = res.irrigate;
		}
		lastOk = true;
		return;
	}

	// ── Failed: keep the last good answer for a while, then fail safe.
	String why = res.reason[0] ? String(res.reason) : ("HTTP " + String(res.httpCode));
	if (lastGoodMs != 0 && millis() - lastGoodMs < RG_STALE_MS)
	{
		RainGaugeStatus = "Not reachable (" + why + ") at " + at + " - keeping last answer: " +
		                  (RAIN_OK_DO_IRRI ? "IRRIGATE" : "SKIP");
	}
	else
	{
		RAIN_OK_DO_IRRI = true;
		RainGaugeStatus = "Not reachable (" + why + ") at " + at + " - irrigating as normal";
	}
	if (lastOk) SaveGenReport("Rain gauge not reachable (" + why + ")");
	lastOk = false;
}
