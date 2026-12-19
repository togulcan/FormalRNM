// SPDX-License-Identifier: MIT
#include "bmc.hpp"

#include <sstream>
#include <stdexcept>

namespace formalrnm {

BmcReport check(const ir::TransitionSystem& /*ts*/, const BmcOptions& /*options*/) {
    throw std::logic_error("BMC engine is not yet implemented");
}

std::string formatTrace(const ir::TransitionSystem& /*ts*/, const Counterexample& /*cex*/,
                        bool /*includeMonitors*/) {
    throw std::logic_error("Trace formatting is not yet implemented");
}

std::string formatReport(const ir::TransitionSystem& ts, const BmcReport& report,
                         bool includeMonitors) {
    std::ostringstream out;
    for (const auto& res : report.results) {
        out << '[' << toString(res.status) << "] " << res.name;
        if (!res.location.empty())
            out << " (" << res.location << ')';
        if (res.status == CheckStatus::Fail && res.cex)
            out << " at cycle " << res.cex->failCycle;
        if (!res.detail.empty())
            out << " — " << res.detail;
        out << '\n';

        if (res.status == CheckStatus::Fail && res.cex)
            out << formatTrace(ts, *res.cex, includeMonitors) << '\n';
    }
    return out.str();
}

} // namespace formalrnm
