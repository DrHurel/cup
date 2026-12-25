module;
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
module cmd;

import scaffold;
import tmpl;
import ui;

namespace cmd {
namespace {

// kind_line describes one kind for `cup template list`: its name, where it
// comes from, and the name pattern it declares, if any.
std::string kind_line(const project::Project& proj, std::string_view kind,
                      const std::optional<std::string>& pattern) {
    const bool project_origin =
        std::filesystem::is_directory(proj.path(tmpl::kProjectTemplateDir, kind));
    std::string line =
        std::format("  {:<18} {}", kind, project_origin ? "project" : "built-in");
    if (pattern.has_value()) {
        line += std::format("  name pattern: {}", *pattern);
    }
    return line;
}

}

std::expected<void, error::Error> template_list() {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
    }

    ui::accent("library component kinds (used by `cup add lib`):");
    const auto family = template_family(*proj);
    for (const auto& kind : tmpl::kinds(proj->root, family)) {
        const auto pattern = tmpl::name_pattern(proj->root, family, kind);
        if (!pattern.has_value()) {
            return std::unexpected(pattern.error());
        }
        ui::emit_line(kind_line(*proj, kind, *pattern));
    }

    // app and test are no lib kinds, so they are listed only for their pattern.
    for (const std::string_view kind : {"app", "test"}) {
        const auto pattern = tmpl::name_pattern(proj->root, family, kind);
        if (!pattern.has_value()) {
            return std::unexpected(pattern.error());
        }
        if (pattern->has_value()) {
            ui::accent(std::format("used by `cup add {}`:", kind));
            ui::emit_line(kind_line(*proj, kind, *pattern));
        }
    }
    return {};
}

std::expected<void, error::Error> template_new(std::span<const std::string> args) {
    auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(std::move(proj).error());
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
    if (!args.empty()) {
        *name = args[0];
    }

    const std::filesystem::path dst = proj->path(tmpl::kProjectTemplateDir, *name);
    if (std::filesystem::is_directory(dst)) {
        auto ok = ui::confirm(
            std::format("{} already exists. overwrite its files?", rel_to(proj->root, dst)), false);
        if (!ok.has_value()) {
            return std::unexpected(std::move(ok).error());
        }
        if (!*ok) {
            ui::skipped(rel_to(proj->root, dst));
            return {};
        }
    }
    if (auto copied = tmpl::copy_builtin(fam, *base, dst); !copied.has_value()) {
        return std::unexpected(std::move(copied).error());
    }

    ui::wrote((std::filesystem::path(tmpl::kProjectTemplateDir) / *name).string() + "/");
    ui::next(std::format("edit the files in {}, then use the kind in `cup add lib`",
                         rel_to(proj->root, dst)));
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
