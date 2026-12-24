// SPDX-License-Identifier: MIT
#include "diagnostics.hpp"

#include <slang/text/SourceLocation.h>
#include <slang/text/SourceManager.h>

#include <algorithm>
#include <filesystem>

namespace formalrnm::frontend {

namespace {

/// A ConvertError whose message already names the offending source line.
class LocatedConvertError final : public ConvertError {
public:
    using ConvertError::ConvertError;
};

} // namespace

std::string atLocation(const std::string& loc) {
    return loc.empty() ? std::string{} : " at " + loc;
}

void Diagnostics::warnOnce(std::string msg) {
    if (std::find(warnings_.begin(), warnings_.end(), msg) == warnings_.end())
        warn(std::move(msg));
}

std::string Diagnostics::locString(slang::SourceLocation loc) const {
    if (!loc)
        return {};
    auto file = sm_.getFileName(loc);
    auto line = sm_.getLineNumber(loc);
    std::string base = std::filesystem::path(file).filename().string();
    return base + ":" + std::to_string(line);
}

std::string Diagnostics::at(slang::SourceLocation loc) const {
    return atLocation(locString(loc));
}

void Diagnostics::rethrowWithLocation(const ConvertError& err, slang::SourceLocation loc) const {
    const std::string at = locString(loc);
    const std::string msg = err.what();
    const std::string file = at.substr(0, at.rfind(':') + 1);
    if (at.empty() || dynamic_cast<const LocatedConvertError*>(&err) ||
        msg.find(file) != std::string::npos)
        throw LocatedConvertError(msg);
    throw LocatedConvertError(msg + " at " + at);
}

} // namespace formalrnm::frontend
