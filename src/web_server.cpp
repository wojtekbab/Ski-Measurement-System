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
    h1{margin-bottom:4px}.muted{color:#61717e}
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
    #status{min-height:1.4em}
  </style>
</head>
<body>
  <h1>Ski Timer</h1>
  <div class="muted">Local timing results</div>
  <section class="card">
    <strong id="active">No active run</strong>
    <div id="status" class="muted">Connecting...</div>
  </section>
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
        document.getElementById("active").textContent=data.active
          ?"Run "+data.activeSequence+" in progress":"No active run";
        document.getElementById("status").textContent=data.storageOk
          ?"Connected · history saved in device memory"
          :"Connected · storage error; new results may not survive a restart";
        render();
      }catch(error){
        document.getElementById("status").textContent="Connection error: "+error.message;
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
        document.getElementById("status").textContent="Reset failed: "+error.message;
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

void handleResults() {
  String json;
  json.reserve(96 + results->resultCount() * 100);
  json = "{\"storageOk\":";
  json += results->storageHealthy() ? "true" : "false";
  json += ",\"active\":";
  json += results->hasActiveMeasurement() ? "true" : "false";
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
