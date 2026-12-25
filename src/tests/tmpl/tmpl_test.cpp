
#include <catch2/catch_test_macros.hpp>

#include "TestCompat.hpp"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

#include "TempDir.hpp"

import tmpl;

namespace {

using cup::test::TempDir;

const std::filesystem::path kBuiltinsOnly;

[[nodiscard]] bool contains(const std::vector<std::string>& list, std::string_view want) {
    return std::ranges::find(list, want) != list.end();
}

}

TEST_CASE("exists finds built-in templates and rejects absent ones", "[tmpl][exists]") {
    REQUIRE(tmpl::exists(kBuiltinsOnly, "headers", "class", "source.h.tmpl"));
    REQUIRE_FALSE(tmpl::exists(kBuiltinsOnly, "headers", "class", "nope.tmpl"));
}

TEST_CASE("read returns built-in template content", "[tmpl][read]") {
    const auto got = tmpl::read(kBuiltinsOnly, "headers", "class", "source.h.tmpl");
    REQUIRE(got.has_value());
    REQUIRE_FALSE(got->empty());
}

TEST_CASE("read reports a missing template", "[tmpl][read]") {
    const auto got = tmpl::read(kBuiltinsOnly, "headers", "class", "nope.tmpl");
    REQUIRE_FALSE(got.has_value());
}

TEST_CASE("is_compiled distinguishes .h/.cpp pairs from header-only kinds", "[tmpl][compiled]") {
    REQUIRE(tmpl::is_compiled(kBuiltinsOnly, "headers", "class"));
    REQUIRE_FALSE(tmpl::is_compiled(kBuiltinsOnly, "headers", "templated-class"));
    REQUIRE_FALSE(tmpl::is_compiled(kBuiltinsOnly, "modules", "class"));
}

TEST_CASE("kinds lists component kinds and excludes the special dirs", "[tmpl][kinds]") {
    const auto kinds = tmpl::kinds(kBuiltinsOnly, "headers");
    for (const auto* want : {"class", "interface", "templated-class"}) {
        INFO("expected component kind: " << want);
        REQUIRE(contains(kinds, want));
    }
    for (const auto* excluded : {"app", "test", "project"}) {
        INFO("special dir that must not be offered: " << excluded);
        REQUIRE_FALSE(contains(kinds, excluded));
    }
}

TEST_CASE("kinds finds modules-family kinds by their interface unit", "[tmpl][kinds]") {
    REQUIRE(contains(tmpl::kinds(kBuiltinsOnly, "modules"), "class"));
}

TEST_CASE("builtin_kinds includes the special dirs", "[tmpl][kinds]") {
    const auto kinds = tmpl::builtin_kinds("headers");
    for (const auto* want : {"app", "test", "project", "class"}) {
        INFO("expected built-in dir: " << want);
        REQUIRE(contains(kinds, want));
    }
}

TEST_CASE("a project-local template overrides the built-in", "[tmpl][override]") {
    const TempDir root;
    root.write(std::filesystem::path(tmpl::kProjectTemplateDir) / "class" / "source.h.tmpl",
               "OVERRIDE");

    const auto got = tmpl::read(root, "headers", "class", "source.h.tmpl");
    REQUIRE(got.has_value());
    REQUIRE(*got == "OVERRIDE");
    REQUIRE(tmpl::exists(root, "headers", "class", "source.h.tmpl"));
}

TEST_CASE("a project-local directory adds a new kind", "[tmpl][override][kinds]") {
    const TempDir root;
    root.write(std::filesystem::path(tmpl::kProjectTemplateDir) / "widget" / "source.hpp.tmpl",
               "// widget");

    REQUIRE(contains(tmpl::kinds(root, "headers"), "widget"));
}

TEST_CASE("kinds ignores project template entries that are not usable kinds",
          "[tmpl][kinds][override]") {
    const TempDir root;
    const std::filesystem::path templates(tmpl::kProjectTemplateDir);
    root.write(templates / "notes.md", "not a kind");
    root.write(templates / "empty-kind" / "README.md", "no source here");

    const auto kinds = tmpl::kinds(root, "headers");
    REQUIRE_FALSE(contains(kinds, "notes.md"));
    REQUIRE_FALSE(contains(kinds, "empty-kind"));
    REQUIRE(contains(kinds, "class"));
}

TEST_CASE("is_compiled needs both halves of the declaration/definition pair",
          "[tmpl][compiled][override]") {
    const TempDir root;
    root.write(std::filesystem::path(tmpl::kProjectTemplateDir) / "halfclass" /
                   "source.h.tmpl",
               "// declaration only");

    REQUIRE(tmpl::exists(root, "headers", "halfclass", "source.h.tmpl"));
    REQUIRE_FALSE(tmpl::exists(root, "headers", "halfclass", "source.cpp.tmpl"));
    REQUIRE_FALSE(tmpl::is_compiled(root, "headers", "halfclass"));
    REQUIRE_FALSE(contains(tmpl::kinds(root, "headers"), "halfclass"));
}

TEST_CASE("copy_builtin writes every file of a built-in kind", "[tmpl][copy]") {
    const TempDir tmp;
    const std::filesystem::path dst = tmp.path() / "copied";

    REQUIRE(tmpl::copy_builtin("headers", "class", dst).has_value());
    for (const auto* name : {"source.h.tmpl", "source.cpp.tmpl", "CMakeLists.txt.tmpl"}) {
        INFO("expected copied file: " << name);
        REQUIRE(std::filesystem::exists(dst / name));
    }
}

TEST_CASE("copy_builtin reports an unknown kind", "[tmpl][copy]") {
    const TempDir tmp;
    REQUIRE_FALSE(tmpl::copy_builtin("headers", "ghost", tmp.path() / "copied").has_value());
}

TEST_CASE("an unreadable override falls through to the built-in", "[tmpl][override]") {
    if (!cup::test::permission_bits_enforced()) {
        SKIP("root (and Windows) ignores the permission bits, so the override stays readable");
    }
    const TempDir root;
    const std::filesystem::path override_file =
        std::filesystem::path(tmpl::kProjectTemplateDir) / "class" / "source.h.tmpl";
    root.write(override_file, "OVERRIDE");
    std::filesystem::permissions(root.path() / override_file, std::filesystem::perms::none);

    REQUIRE(tmpl::exists(root, "headers", "class", "source.h.tmpl"));

    const auto got = tmpl::read(root, "headers", "class", "source.h.tmpl");
    REQUIRE(got.has_value());
    REQUIRE(*got != "OVERRIDE");
    REQUIRE(*got == tmpl::read(kBuiltinsOnly, "headers", "class", "source.h.tmpl").value());
}

TEST_CASE("copy_builtin reports a destination it cannot create", "[tmpl][copy]") {
    const TempDir tmp;
    tmp.write("blocker", "not a directory");

    const auto copied = tmpl::copy_builtin("headers", "class", tmp.path() / "blocker" / "sub");
    REQUIRE_FALSE(copied.has_value());
    REQUIRE(copied.error().message().starts_with("creating "));
}

TEST_CASE("copy_builtin reports a file it cannot write", "[tmpl][copy]") {
    const TempDir tmp;
    const std::filesystem::path dst = tmp.path() / "copied";
    std::filesystem::create_directories(dst / "source.h.tmpl");

    const auto copied = tmpl::copy_builtin("headers", "class", dst);
    REQUIRE_FALSE(copied.has_value());
    REQUIRE(copied.error().message() ==
            std::format("writing {}", (dst / "source.h.tmpl").string()));
}

TEST_CASE("name_pattern is absent unless the kind declares one", "[tmpl][name-pattern]") {
    const TempDir root;
    const std::filesystem::path templates(tmpl::kProjectTemplateDir);
    root.write(templates / "blank" / tmpl::kNamePatternFile, " \n");
    root.write(templates / "interface" / tmpl::kNamePatternFile, "  I[A-Z]\\w*\r\n");

    for (const auto* family : {"headers", "modules"}) {
        for (const auto& kind : tmpl::builtin_kinds(family)) {
            INFO("built-in kind: " << family << "/" << kind);
            const auto pattern = tmpl::name_pattern(kBuiltinsOnly, family, kind);
            REQUIRE(pattern.has_value());
            REQUIRE_FALSE(pattern->has_value());
        }
    }
    REQUIRE_FALSE(tmpl::name_pattern(root, "modules", "blank").value().has_value());
    REQUIRE(tmpl::name_pattern(root, "modules", "interface").value() == "I[A-Z]\\w*");
}

TEST_CASE("name_rule matches the whole name and explains a refusal", "[tmpl][name-pattern]") {
    const TempDir root;
    root.write(std::filesystem::path(tmpl::kProjectTemplateDir) / "interface" /
                   tmpl::kNamePatternFile,
               "I[A-Z]+");

    const auto rule = tmpl::name_rule(root, "modules", "interface");
    REQUIRE(rule.has_value());
    REQUIRE((*rule)("ISHAPE").has_value());
    REQUIRE_FALSE((*rule)("IShape").has_value());

    const auto refused = (*rule)("Shape");
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().message() ==
            "\"Shape\" does not match the name pattern of template \"interface\": I[A-Z]+");

    const auto none = tmpl::name_rule(root, "modules", "class");
    REQUIRE(none.has_value());
    REQUIRE_FALSE(static_cast<bool>(*none));
}

TEST_CASE("name_rule names the template and its invalid pattern", "[tmpl][name-pattern]") {
    const TempDir root;
    root.write(std::filesystem::path(tmpl::kProjectTemplateDir) / "widget" /
                   tmpl::kNamePatternFile,
               "([A-Z");

    const auto rule = tmpl::name_rule(root, "modules", "widget");
    REQUIRE_FALSE(rule.has_value());
    REQUIRE(rule.error().message().contains("\"widget\""));
    REQUIRE(rule.error().message().contains("([A-Z"));
}

TEST_CASE("a name pattern that cannot be read is an error, not a missing rule",
          "[tmpl][name-pattern]") {
    if (!cup::test::permission_bits_enforced()) {
        SKIP("root (and Windows) ignores the permission bits, so the pattern stays readable");
    }
    const TempDir root;
    const std::filesystem::path file =
        std::filesystem::path(tmpl::kProjectTemplateDir) / "class" / tmpl::kNamePatternFile;
    root.write(file, "C.*");
    std::filesystem::permissions(root.path() / file, std::filesystem::perms::none);

    REQUIRE_FALSE(tmpl::name_pattern(root, "modules", "class").has_value());
    REQUIRE_FALSE(tmpl::name_rule(root, "modules", "class").has_value());
}
