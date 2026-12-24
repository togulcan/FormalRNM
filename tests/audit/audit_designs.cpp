// SPDX-License-Identifier: MIT
#include "audit_designs.hpp"

#include <algorithm>

namespace formalrnm::audit {

std::vector<std::filesystem::path> collectAllDesigns() {
    std::vector<std::filesystem::path> files;
    for (const auto& dir :
         {std::filesystem::path(FORMALRNM_EXAMPLES_DIR),
          std::filesystem::path(FORMALRNM_REGRESSION_DESIGNS_DIR),
          std::filesystem::path(FORMALRNM_REGRESSION_DESIGNS_DIR) / "multiclock"}) {
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".sv")
                files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

ConvertOptions convertOptionsFor(const std::filesystem::path& design) {
    ConvertOptions opts;
    opts.multiClock = design.parent_path().filename() == "multiclock";
    return opts;
}

const Property* findPropertyByName(const TransitionSystem& ts, const std::string& name) {
    for (const auto& p : ts.properties) {
        if (p.name == name)
            return &p;
    }
    return nullptr;
}

} // namespace formalrnm::audit
