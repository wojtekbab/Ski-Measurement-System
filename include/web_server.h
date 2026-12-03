#pragma once

namespace Timing {

class ResultsManager;

bool beginWebServer(ResultsManager &results_manager);
void handleWebServer();

}  // namespace Timing
