#pragma once

namespace Timing {

class ResultsManager;

bool beginWebServer(ResultsManager &results_manager);
void updateWebStatus(const char *status, bool link_ok, bool beam_ok);
void handleWebServer();

}  // namespace Timing
