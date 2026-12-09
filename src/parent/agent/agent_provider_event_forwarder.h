#pragma once

#include <iostream>
#include <istream>
#include <ostream>

namespace moe::parent {

// Observational hook helper invoked by provider hooks (`workspace_parent
// --forward-agent-hook-event`). Always writes `{}` to `output` and returns 0 so queue integration
// errors never block a provider.
int run_agent_provider_event_forwarder(std::istream& input = std::cin,
                                       std::ostream& output = std::cout);

}  // namespace moe::parent
