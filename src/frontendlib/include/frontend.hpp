// SPDX-License-Identifier: MIT
//
// SystemVerilog frontend: parses and elaborates sources with slang.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace slang::driver {
class Driver;
}
namespace slang::ast {
class Compilation;
class InstanceSymbol;
} // namespace slang::ast

namespace formalrnm {

struct FrontendOptions {
    std::vector<std::string> files;
    /// Preprocessor defines. `FORMAL` is always added.
    std::vector<std::string> defines;
    std::vector<std::string> includeDirs;
    /// Top-level SV parameter overrides passed as `-G name=value` to slang.
    std::map<std::string, std::string> params;
    /// Top module; if unset slang picks the (single) uninstantiated module.
    std::optional<std::string> top;
};

/// An elaborated design. Owns the slang driver (source manager) and the
/// compilation so AST references stay valid for the Design's lifetime.
class Design {
public:
    Design(std::unique_ptr<slang::driver::Driver> driver,
           std::unique_ptr<slang::ast::Compilation> compilation);
    ~Design();
    Design(const Design&) = delete;
    Design& operator=(const Design&) = delete;

    slang::ast::Compilation& compilation() { return *compilation_; }
    const slang::driver::Driver& driver() const { return *driver_; }

    /// The single top-level instance.
    const slang::ast::InstanceSymbol& top() const;

private:
    std::unique_ptr<slang::driver::Driver> driver_;
    std::unique_ptr<slang::ast::Compilation> compilation_;
};

struct ElaborationResult {
    std::unique_ptr<Design> design; ///< Null on failure.
    std::string diagnostics;        ///< Rendered slang diagnostics (errors and warnings).
    bool ok() const { return design != nullptr; }
};

/// Configures and runs slang parsing and elaboration for a set of options.
class FrontendDriver {
public:
    explicit FrontendDriver(const FrontendOptions& options);

    ElaborationResult elaborate() const;

private:
    std::vector<std::string> buildCommandLineArgs() const;
    static void configureDiagnostics(slang::driver::Driver& driver);

    const FrontendOptions& options_;
};

/// Parses and elaborates the given sources with `-DFORMAL`.
ElaborationResult elaborate(const FrontendOptions& options);

} // namespace formalrnm
