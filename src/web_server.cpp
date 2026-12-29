#include "web_server.h"

#include <Arduino.h>
#include <WebServer.h>
#include <WiFi.h>

#include "results_manager.h"

namespace Timing {
namespace {

constexpr char k_access_point_name[] = "SkiTimer";
constexpr char k_access_point_password[] = "SkiTimer123";
constexpr char k_index_html[] PROGMEM = R"HTML(
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Ski Timer</title>
  <style>
    :root{font-family:system-ui,sans-serif;color:#14202b;background:#f2f5f7}
    body{max-width:900px;margin:0 auto;padding:20px}
    h1{margin:0 0 16px}.muted{color:#61717e}
    h2{font-size:.9rem;font-weight:600;color:#61717e;margin:16px 0 6px}
    .card{background:white;border-radius:12px;padding:18px;margin:16px 0;box-shadow:0 2px 10px #14202b12}
    .toolbar{display:flex;gap:10px;flex-wrap:wrap}
    button{border:0;border-radius:8px;padding:11px 15px;background:#1769aa;color:white;font-weight:600}
    button.active{background:#123d5b}
    button.danger{background:transparent;color:#8f3a3a;border:1px solid #c99;padding:8px 11px;font-size:.85rem}
    .footer-actions{display:flex;justify-content:flex-end;margin-top:18px}
    .table-wrap{overflow-x:auto}table{width:100%;border-collapse:collapse}
    th,td{text-align:left;padding:10px;border-bottom:1px solid #e4e9ed;white-space:nowrap}
    .result-time{font-weight:700;font-size:1.05em}
    .debug-heading{color:#87939d;font-size:.85em;font-weight:500}
    .debug-time{color:#71808b;font-size:.88em}
    th{color:#52616d}.empty{text-align:center;padding:24px;color:#61717e}
    .display{background:white;color:#14202b;border-radius:12px;padding:18px;margin:16px 0;box-shadow:0 2px 10px #14202b12}
    .display-top,.display-bottom{display:flex;align-items:center;justify-content:space-between;gap:12px}
    .display-top{font-family:monospace;font-size:1rem}
    .indicators{display:flex;gap:14px}
    .indicator{white-space:nowrap}
    .lamp{display:inline-block;width:9px;height:9px;margin-left:3px;border-radius:50%;vertical-align:1px}
    .lamp.ok{background:#2e9a5f}.lamp.bad{background:#d64d4d}
    .display-rule{height:1px;background:#e4e9ed;margin:12px 0}
    .last-label{color:#61717e;font-size:.85rem}
    #last-time{font-size:clamp(2.4rem,10vw,4rem);font-weight:700;line-height:1.2}
    .display-bottom{font-family:monospace;font-size:.9rem}
    #gate-status{font-weight:700}
    #connection{min-height:1.4em;margin-top:12px;color:#61717e}
    #connection.error{color:#a53636}
  </style>
</head>
<body>
  <h1>Ski Timer</h1>
  <h2>Live START display</h2>
  <section class="display" aria-label="START gate status">
    <div class="display-top">
      <strong>START</strong>
      <div class="indicators">
        <span class="indicator">A:<span id="active">0</span></span>
        <span class="indicator" aria-label="Radio link">L<span id="link" class="lamp bad"></span></span>
        <span class="indicator" aria-label="Beam">B<span id="beam" class="lamp bad"></span></span>
      </div>
    </div>
    <div class="display-rule"></div>
    <div class="last-label">LAST TIME</div>
    <div id="last-time">--.--</div>
    <div class="display-rule"></div>
    <div class="display-bottom">
      <strong id="gate-status">Connecting...</strong>
      <span id="run-info">I:1</span>
    </div>
  </section>
  <div id="connection" role="status">Connecting to START...</div>
  <h2>Saved results</h2>
  <section class="card">
    <div class="toolbar">
      <button id="by-time" class="active">Fastest first</button>
      <button id="by-index">Newest first</button>
    </div>
    <p id="count" class="muted"></p>
    <div class="table-wrap">
      <table>
        <thead><tr><th>#</th><th>Time</th><th class="debug-heading">Start (debug)</th><th class="debug-heading">Finish (debug)</th></tr></thead>
        <tbody id="results"></tbody>
      </table>
    </div>
    <div class="footer-actions">
      <button id="clear" class="danger">Clear history</button>
    </div>
  </section>
  <script>
    let records=[];
    let sortMode="time";
    const formatTime=us=>{
      const centiseconds=Math.round(us/10000);
      const totalSeconds=Math.floor(centiseconds/100);
      if(totalSeconds<60)return (centiseconds/100).toFixed(2)+" s";
      const minutes=Math.floor(totalSeconds/60);
      const seconds=String(totalSeconds%60).padStart(2,"0");
      const fraction=String(centiseconds%100).padStart(2,"0");
      return minutes+":"+seconds+"."+fraction;
    };
    function render(){
      const sorted=[...records].sort((a,b)=>sortMode==="time"
        ? a.elapsedUs-b.elapsedUs || b.index-a.index
        : b.index-a.index);
      const body=document.getElementById("results");
      body.replaceChildren();
      document.getElementById("count").textContent=records.length+" saved run(s)";
      if(!sorted.length){
        const row=body.insertRow(),cell=row.insertCell();
        cell.colSpan=4;cell.className="empty";cell.textContent="No saved results yet";
        return;
      }
      for(const result of sorted){
        const row=body.insertRow();
        const values=[result.index,formatTime(result.elapsedUs),
          (result.startUs/1000000).toFixed(3)+" s",
          (result.finishUs/1000000).toFixed(3)+" s"];
        values.forEach((value,index)=>{
          const cell=row.insertCell();
          if(index===1)cell.className="result-time";
          else if(index>1)cell.className="debug-time";
          cell.textContent=value;
        });
      }
    }
    async function refresh(){
      try{
        const response=await fetch("/api/results",{cache:"no-store"});
        if(!response.ok)throw new Error("HTTP "+response.status);
        const data=await response.json();
        records=data.results;
        document.getElementById("active").textContent=data.activeRuns;
        document.getElementById("link").className="lamp "+(data.linkOk?"ok":"bad");
        document.getElementById("beam").className="lamp "+(data.beamOk?"ok":"bad");
        document.getElementById("gate-status").textContent=data.gateStatus;
        document.getElementById("run-info").textContent=data.active
          ?"R:"+data.displayIndex:"I:"+data.displayIndex;
        document.getElementById("last-time").textContent=data.hasLastTime
          ?formatTime(data.lastTimeUs):"--.--";
        const connection=document.getElementById("connection");
        connection.className=data.storageOk?"":"error";
        connection.textContent=data.storageOk
          ?"Connected to START"
          :"Connected to START · storage error; new results may not survive a restart";
        render();
      }catch(error){
        const connection=document.getElementById("connection");
        connection.className="error";
        connection.textContent="Connection error: "+error.message;
      }
    }
    document.getElementById("by-time").onclick=()=>{
      sortMode="time";
      document.getElementById("by-time").classList.add("active");
      document.getElementById("by-index").classList.remove("active");
      render();
    };
    document.getElementById("by-index").onclick=()=>{
      sortMode="index";
      document.getElementById("by-index").classList.add("active");
      document.getElementById("by-time").classList.remove("active");
      render();
    };
    document.getElementById("clear").onclick=async()=>{
      try{
        const response=await fetch("/api/reset",{method:"POST"});
        if(!response.ok)throw new Error("HTTP "+response.status);
        await refresh();
      }catch(error){
        const connection=document.getElementById("connection");
        connection.className="error";
        connection.textContent="Reset failed: "+error.message;
      }
    };
    refresh();
    setInterval(refresh,2000);
  </script>
</body>
</html>
)HTML";

WebServer server(80);
ResultsManager *results = nullptr;
const char *gate_status = "CLEAR BEAM";
bool gate_link_ok = false;
bool gate_beam_ok = false;

void handleResults() {
  String json;
  json.reserve(96 + results->resultCount() * 100);
  json = "{\"storageOk\":";
  json += results->storageHealthy() ? "true" : "false";
  json += ",\"active\":";
  json += results->hasActiveMeasurement() ? "true" : "false";
  json += ",\"activeRuns\":";
  json += results->hasActiveMeasurement() ? "1" : "0";
  json += ",\"displayIndex\":";
  json += String(results->hasActiveMeasurement() ? results->activeIndex()
                                                 : results->nextIndex());
  json += ",\"hasLastTime\":";
  json += results->hasLatestResultThisSession() ? "true" : "false";
  json += ",\"lastTimeUs\":";
  json += String(results->hasLatestResultThisSession()
                     ? results->latestResult().elapsed_us
                     : 0);
  json += ",\"gateStatus\":\"";
  json += gate_status;
  json += "\",\"linkOk\":";
  json += gate_link_ok ? "true" : "false";
  json += ",\"beamOk\":";
  json += gate_beam_ok ? "true" : "false";
  json += ",\"activeSequence\":";
  json += String(results->activeSequence());
  json += ",\"results\":[";

  for (size_t i = 0; i < results->resultCount(); ++i) {
    if (i > 0) {
      json += ',';
    }
    const CompletedResult &result = results->resultAt(i);
    json += "{\"index\":";
    json += String(result.index);
    json += ",\"elapsedUs\":";
    json += String(result.elapsed_us);
    json += ",\"startUs\":";
    json += String(result.start_elapsed_us);
    json += ",\"finishUs\":";
    json += String(result.finish_elapsed_us);
    json += '}';
  }

  json += "]}";
  server.send(200, "application/json", json);
}

void handleReset() {
  if (!results->clearHistory()) {
    server.send(500, "application/json",
                "{\"error\":\"Could not clear stored history\"}");
    return;
  }
  server.send(200, "application/json", "{\"cleared\":true}");
}

}  // namespace

void updateWebStatus(const char *status, bool link_ok, bool beam_ok) {
  gate_status = status;
  gate_link_ok = link_ok;
  gate_beam_ok = beam_ok;
}

bool beginWebServer(ResultsManager &results_manager) {
  results = &results_manager;
  WiFi.mode(WIFI_AP);
  if (!WiFi.softAP(k_access_point_name, k_access_point_password)) {
    Serial.println(F("ERROR: Wi-Fi access point could not be started."));
    return false;
  }

  server.on("/", HTTP_GET, []() {
    server.send_P(200, "text/html", k_index_html);
  });
  server.on("/api/results", HTTP_GET, handleResults);
  server.on("/api/reset", HTTP_POST, handleReset);
  server.onNotFound([]() {
    server.send(404, "application/json", "{\"error\":\"Not found\"}");
  });
  server.begin();

  Serial.print(F("Wi-Fi access point: "));
  Serial.println(k_access_point_name);
  Serial.print(F("Web page: http://"));
  Serial.println(WiFi.softAPIP());
  return true;
}

void handleWebServer() {
  server.handleClient();
}

}  // namespace Timing
