// SPDX-License-Identifier: MIT
//
// Warnings and source locations in messages.
#pragma once

#include "convert.hpp"

#include <string>
#include <vector>

namespace slang {
class SourceLocation;
class SourceManager;
} // namespace slang

namespace formalrnm::frontend {

/// Formats " at file.sv:12", or nothing if the location is unknown.
std::string atLocation(const std::string& loc);

class Diagnostics {
public:
    /// Warnings are appended to `warnings`.
    Diagnostics(const slang::SourceManager& sm, std::vector<std::string>& warnings) :
        sm_(sm), warnings_(warnings) {}

    void warn(std::string msg) { warnings_.push_back(std::move(msg)); }
    /// Issues a warning unless the same one was issued before.
    void warnOnce(std::string msg);

    /// "file.sv:12", or an empty string if the location is unknown.
    std::string locString(slang::SourceLocation loc) const;
    /// " at file.sv:12", ready to be appended to a message.
    std::string at(slang::SourceLocation loc) const;

    /// Rethrows `err`, adding the source location unless the message already names one.
    [[noreturn]] void rethrowWithLocation(const ConvertError& err, slang::SourceLocation loc) const;

private:
    const slang::SourceManager& sm_;
    std::vector<std::string>& warnings_;
};

} // namespace formalrnm::frontend
