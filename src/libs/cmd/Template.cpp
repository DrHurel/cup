module;
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
module cmd;

import scaffold;
import tmpl;
import ui;

namespace cmd {

std::expected<void, error::Error> template_list() {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }

    ui::accent("library component kinds (used by `cup add lib`):");
    for (const auto& kind : tmpl::kinds(proj->root, template_family(*proj))) {
        const bool project_origin =
            std::filesystem::is_directory(proj->path(tmpl::kProjectTemplateDir, kind));
        ui::emit_line(std::format("  {:<18} {}", kind, project_origin ? "project" : "built-in"));
    }
    return {};
}

namespace {

struct NewOptions {
    std::string name;
    std::string from;
};

std::expected<NewOptions, error::Error> parse_new_args(std::span<const std::string> args) {
    constexpr std::string_view kFrom = "--from";
    NewOptions opts;
    std::size_t i = 0;
    while (i < args.size()) {
        const std::string_view arg = args[i];
        ++i;
        const bool joined = arg.starts_with("--from=");
        if (joined || arg == kFrom) {
            // The value is joined (--from=x) or the next argument (--from x).
            opts.from = joined ? std::string(arg.substr(kFrom.size() + 1)) : std::string{};
            if (!joined && i < args.size()) {
                opts.from = args[i];
                ++i;
            }
            if (opts.from.empty()) {
                return std::unexpected(error::Error("--from needs a source file"));
            }
        } else if (arg.starts_with("-")) {
            return std::unexpected(error::Error(std::format(
                "unknown flag \"{}\" (usage: cup template new [name] [--from <file>])", arg)));
        } else if (!opts.name.empty()) {
            return std::unexpected(error::Error(std::format("unexpected argument \"{}\"", arg)));
        } else {
            opts.name = arg;
        }
    }
    return opts;
}

// confirm_overwrite asks before writing into an existing kind. False means the
// user declined, which is a skip rather than an error.
std::expected<bool, error::Error> confirm_overwrite(const project::Project& proj,
                                                    const std::filesystem::path& dst) {
    if (!std::filesystem::is_directory(dst)) {
        return true;
    }
    auto ok = ui::confirm(
        std::format("{} already exists. overwrite its files?", rel_to(proj.root, dst)), false);
    if (ok.has_value() && !*ok) {
        ui::skipped(rel_to(proj.root, dst));
    }
    return ok;
}

void report_new_kind(const project::Project& proj, const std::filesystem::path& dst) {
    ui::wrote((std::filesystem::path(tmpl::kProjectTemplateDir) / dst.filename()).string() + "/");
    ui::next(std::format("edit the files in {}, then use the kind in `cup add lib`",
                         rel_to(proj.root, dst)));
}

// validate_source_kind refuses the names under which a kind made from source
// could not be used by `cup add lib`.
std::expected<void, error::Error> validate_source_kind(const tmpl::ComponentSource& source,
                                                       std::string_view name) {
    if (auto valid = scaffold::validate_non_empty(name); !valid.has_value()) {
        return valid;
    }
    if (name == "." || name == ".." || name.find_first_of("/\\") != std::string_view::npos) {
        return std::unexpected(error::Error("a template kind's name must not be a path"));
    }
    if (name == "app" || name == "test" || name == "project") {
        return std::unexpected(
            error::Error(std::format("\"{}\" is reserved: it is not a library component kind", name)));
    }
    // The built-in's .h/.cpp pair would take precedence over a lone header.
    if (!source.definition_text.has_value() && tmpl::is_compiled({}, source.family, name)) {
        return std::unexpected(error::Error(std::format(
            "the built-in kind \"{}\" is a .h/.cpp pair, which a single header cannot override: "
            "pick another name",
            name)));
    }
    return {};
}

std::expected<std::string, error::Error> source_symbol(const tmpl::ComponentSource& source) {
    const auto guess = tmpl::detect_symbol(source);
    if (guess.sure) {
        ui::detected(std::format("symbol \"{}\"", guess.name));
        return guess.name;
    }
    return ui::text("which symbol names the component?", guess.name,
                    [&source](std::string_view name) -> std::expected<void, error::Error> {
                        if (tmpl::has_identifier(source, name)) {
                            return {};
                        }
                        return std::unexpected(error::Error("must be an identifier of the source"));
                    });
}

std::expected<void, error::Error> template_from_source(const project::Project& proj,
                                                       const NewOptions& opts) {
    auto source = tmpl::load_source(template_family(proj), opts.from);
    if (!source.has_value()) {
        return std::unexpected(std::move(source).error());
    }
    const auto validate = [&source](std::string_view name) {
        return validate_source_kind(*source, name);
    };

    std::string name = opts.name;
    if (name.empty()) {
        auto answer = ui::text("new template kind name?", source->stem(), validate);
        if (!answer.has_value()) {
            return std::unexpected(std::move(answer).error());
        }
        name = *std::move(answer);
    } else if (auto valid = validate(name); !valid.has_value()) {
        return valid;
    }

    if (!source->definition_path.empty()) {
        ui::detected(std::format("{} + {}", source->interface_path.filename().string(),
                                 source->definition_path.filename().string()));
    }
    auto symbol = source_symbol(*source);
    if (!symbol.has_value()) {
        return std::unexpected(std::move(symbol).error());
    }

    const std::filesystem::path dst = proj.path(tmpl::kProjectTemplateDir, name);
    auto proceed = confirm_overwrite(proj, dst);
    if (!proceed.has_value()) {
        return std::unexpected(std::move(proceed).error());
    }
    if (!*proceed) {
        return {};
    }
    if (auto written = tmpl::write_source_kind(*source, *symbol, dst); !written.has_value()) {
        return written;
    }
    report_new_kind(proj, dst);
    return {};
}

}  // namespace

std::expected<void, error::Error> template_new(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }
    const auto opts = parse_new_args(args);
    if (!opts.has_value()) {
        return std::unexpected(opts.error());
    }
    if (!opts->from.empty()) {
        return template_from_source(*proj, *opts);
    }
    const auto fam = template_family(*proj);

    auto base = ui::select_one("copy which built-in template as a starting point?",
                               tmpl::builtin_kinds(fam), "class");
    if (!base.has_value()) {
        return std::unexpected(std::move(base).error());
    }

    auto name = ui::text("new template kind name?", *base, scaffold::validate_non_empty);
    if (!name.has_value()) {
        return std::unexpected(std::move(name).error());
    }
    if (!opts->name.empty()) {
        *name = opts->name;
    }

    const std::filesystem::path dst = proj->path(tmpl::kProjectTemplateDir, *name);
    auto proceed = confirm_overwrite(*proj, dst);
    if (!proceed.has_value()) {
        return std::unexpected(std::move(proceed).error());
    }
    if (!*proceed) {
        return {};
    }
    if (auto copied = tmpl::copy_builtin(fam, *base, dst); !copied.has_value()) {
        return std::unexpected(std::move(copied).error());
    }

    report_new_kind(*proj, dst);
    return {};
}

std::expected<void, error::Error> run_template(std::span<const std::string> args) {
    std::string sub = "list";
    std::span<const std::string> rest = args;
    if (!args.empty()) {
        sub = args[0];
        rest = args.subspan(1);
    }
    if (sub == "list") {
        return template_list();
    }
    if (sub == "new") {
        return template_new(rest);
    }
    return std::unexpected(
        error::Error(std::format("unknown template command \"{}\" (want: list, new)", sub)));
}

}
