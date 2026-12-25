// SPDX-License-Identifier: MIT
#include "frontend.hpp"

#include <slang/ast/Compilation.h>
#include <slang/ast/symbols/CompilationUnitSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/diagnostics/TextDiagnosticClient.h>
#include <slang/driver/Driver.h>

#include <stdexcept>

namespace formalrnm {

Design::Design(std::unique_ptr<slang::driver::Driver> driver,
               std::unique_ptr<slang::ast::Compilation> compilation) :
    driver_(std::move(driver)), compilation_(std::move(compilation)) {}

Design::~Design() = default;

const slang::ast::InstanceSymbol& Design::top() const {
    auto tops = compilation_->getRoot().topInstances;
    if (tops.empty())
        throw std::runtime_error("design has no top-level instance");
    return *tops[0];
}

FrontendDriver::FrontendDriver(const FrontendOptions& options) : options_(options) {}

void FrontendDriver::configureDiagnostics(slang::driver::Driver& driver) {
    // Capture diagnostics in a buffer rather than letting slang print them.
    driver.diagEngine.removeClient(driver.textDiagClient);
    driver.textDiagClient = std::make_shared<slang::TextDiagnosticClient>();
    driver.diagEngine.addClient(driver.textDiagClient);
}

std::vector<std::string> FrontendDriver::buildCommandLineArgs() const {
    // Files without a `timescale get the one that slang assumes if no file has one. Otherwise slang
    // would reject a mix of files with and without it.
    std::vector<std::string> args{"formalrnm", "-DFORMAL", "--timescale=1ns/1ns"};
    for (const auto& def : options_.defines)
        args.push_back("-D" + def);
    for (const auto& inc : options_.includeDirs)
        args.push_back("-I" + inc);
    for (const auto& [name, value] : options_.params)
        args.push_back("-G" + name + "=" + value);
    if (options_.top) {
        args.push_back("--top");
        args.push_back(*options_.top);
    }
    for (const auto& f : options_.files)
        args.push_back(f);
    return args;
}

ElaborationResult FrontendDriver::elaborate() const {
    ElaborationResult result;

    auto driver = std::make_unique<slang::driver::Driver>();
    auto& d = *driver;

    configureDiagnostics(d);
    d.addStandardArgs();

    auto args = buildCommandLineArgs();
    std::vector<const char*> argv;
    argv.reserve(args.size());
    for (const auto& a : args)
        argv.push_back(a.c_str());

    auto fail = [&](const std::string& why) {
        result.diagnostics = d.textDiagClient->getString();
        if (!why.empty())
            result.diagnostics += why + "\n";
        return std::move(result);
    };

    if (options_.files.empty())
        return fail("error: no input files");
    if (!d.parseCommandLine(static_cast<int>(argv.size()), argv.data()))
        return fail("error: invalid frontend arguments");
    if (!d.processOptions())
        return fail("error: invalid frontend options");
    if (!d.parseAllSources())
        return fail("");

    auto compilation = d.createCompilation();
    d.reportCompilation(*compilation, /*quiet=*/true);

    if (d.diagEngine.getNumErrors() != 0)
        return fail("");

    if (compilation->getRoot().topInstances.size() != 1) {
        return fail("error: expected exactly one top-level module (found " +
                    std::to_string(compilation->getRoot().topInstances.size()) +
                    "); use --top to select one");
    }

    result.diagnostics = d.textDiagClient->getString();
    result.design = std::make_unique<Design>(std::move(driver), std::move(compilation));
    return result;
}

ElaborationResult elaborate(const FrontendOptions& options) {
    return FrontendDriver(options).elaborate();
}

} // namespace formalrnm
