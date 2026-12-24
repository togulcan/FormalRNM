// SPDX-License-Identifier: MIT
#include "job_config.hpp"

#include "option_registry.hpp"
#include "toml_reader.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace formalrnm {

namespace {

std::string resolvePath(const std::string& raw, const std::filesystem::path& baseDir) {
    if (baseDir.empty() || raw.empty())
        return raw;
    std::filesystem::path p(raw);
    if (p.is_absolute())
        return raw;
    return (baseDir / p).lexically_normal().string();
}

/// The registered options that belong into [design] (conversion) or [check] (verification).
std::vector<const OptionSpec*> optionsOfSection(bool conversion) {
    std::vector<const OptionSpec*> out;
    for (const auto& spec : optionSpecs()) {
        if (spec.affectsConversion() == conversion)
            out.push_back(&spec);
    }
    return out;
}

/// Reads `reset` and `reset_active_low`.
void readReset(const TomlSection& design, ConvertOptions& convert) {
    const auto activeLow = design.boolean("reset_active_low");
    auto signal = design.nonEmptyString("reset");
    if (!signal) {
        if (activeLow)
            throw std::runtime_error("'design.reset_active_low' requires 'design.reset' to be set");
        return;
    }
    if (*signal == "none") {
        if (activeLow) {
            throw std::runtime_error(
                "'design.reset_active_low' cannot be combined with design.reset = \"none\"");
        }
        convert.reset.reset();
        convert.autoAsyncReset = false;
        return;
    }
    if (signal->front() == '!') {
        signal->erase(signal->begin());
        if (signal->empty())
            throw std::runtime_error("'design.reset' must name a signal after '!'");
    }
    convert.reset =
        ResetConfig{.signal = std::move(*signal), .activeLow = activeLow.value_or(true)};
}

void readDesign(const TomlSection& design, const std::filesystem::path& baseDir, JobConfig& job) {
    const auto options = optionsOfSection(/*conversion=*/true);
    design.rejectUnknownKeys(
        {"files", "top", "defines", "include_dirs", "params", "reset", "reset_active_low"},
        options);

    FrontendOptions& frontend = job.frontend;
    for (const auto& file : design.strings("files"))
        frontend.files.push_back(resolvePath(file, baseDir));
    if (frontend.files.empty())
        throw std::runtime_error("'design.files' must contain at least one SystemVerilog file");
    frontend.top = design.nonEmptyString("top");
    frontend.defines = design.strings("defines");
    for (const auto& dir : design.strings("include_dirs"))
        frontend.includeDirs.push_back(resolvePath(dir, baseDir));
    for (auto& [name, value] : design.parameters("params"))
        frontend.params[name] = std::move(value);

    design.readOptions(options, job);
    readReset(design, job.convert);
}

void readCheck(const TomlSection& check, JobConfig& job) {
    const auto options = optionsOfSection(/*conversion=*/false);
    check.rejectUnknownKeys({"property"}, options);
    check.readOptions(options, job);
    job.check.property = check.nonEmptyString("property");
}

void readOutput(const TomlSection& output, const std::filesystem::path& baseDir, JobConfig& job) {
    output.rejectUnknownKeys({"vcd", "dump_ir"});
    if (const auto vcd = output.nonEmptyString("vcd"))
        job.vcdPath = resolvePath(*vcd, baseDir);
    job.dumpIr = output.boolean("dump_ir").value_or(false);
}

} // namespace

JobConfig JobConfigLoader::parseToml(std::string_view tomlText,
                                     const std::filesystem::path& baseDir) {
    toml::table root;
    try {
        root = toml::parse(tomlText);
    } catch (const toml::parse_error& err) {
        throw std::runtime_error("TOML parse error: " + std::string(err.description()));
    }

    static constexpr std::array<std::string_view, 4> kSections{"design", "check", "bmc", "output"};
    for (const auto& [k, _] : root) {
        if (std::ranges::find(kSections, k.str()) == kSections.end())
            throw std::runtime_error("unknown top-level section [" + std::string(k.str()) + "]");
    }

    JobConfig job;
    const auto design = TomlSection::find(root, "design");
    if (!design)
        throw std::runtime_error("job config must contain a [design] table");
    readDesign(*design, baseDir, job);

    // [bmc] is an older name of [check].
    const auto check = TomlSection::find(root, "check");
    const auto bmc = TomlSection::find(root, "bmc");
    if (check && bmc)
        throw std::runtime_error("job config cannot define both [check] and [bmc] sections");
    if (check || bmc)
        readCheck(check ? *check : *bmc, job);

    if (const auto output = TomlSection::find(root, "output"))
        readOutput(*output, baseDir, job);
    return job;
}

JobConfig JobConfigLoader::loadFile(const std::string& path) {
    std::ifstream is(path);
    if (!is)
        throw std::runtime_error("unable to open job file: " + path);
    std::ostringstream ss;
    ss << is.rdbuf();
    return parseToml(ss.str(), std::filesystem::path(path).parent_path());
}

JobConfig parseJobToml(std::string_view tomlText, const std::filesystem::path& baseDir) {
    return JobConfigLoader::parseToml(tomlText, baseDir);
}

JobConfig loadJobFile(const std::string& path) {
    return JobConfigLoader::loadFile(path);
}

} // namespace formalrnm
