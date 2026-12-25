
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "TestCompat.hpp"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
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

// --- from an existing source ----------------------------------------------

namespace {

// kind_from writes the kind for file (relative to dir) into dir/kind and
// returns one of its templates.
std::string kind_from(const TempDir& dir, std::string_view family, std::string_view file,
                      std::string_view symbol, std::string_view name) {
    const auto source = tmpl::load_source(family, dir.path() / file);
    REQUIRE(source.has_value());
    REQUIRE(tmpl::write_source_kind(*source, symbol, dir.path() / "kind").has_value());
    const auto text = tmpl::detail::read_file(dir.path() / "kind" / name);
    REQUIRE(text.has_value());
    return *text;
}

tmpl::SymbolGuess guess(std::string_view file, std::string_view text) {
    const TempDir dir;
    dir.write(file, text);
    const auto source = tmpl::load_source("headers", dir.path() / file);
    REQUIRE(source.has_value());
    return tmpl::detect_symbol(*source);
}

}

TEST_CASE("a header becomes a template with its names as placeholders", "[tmpl][source]") {
    const TempDir dir;
    dir.write("widget.hpp",
              "#ifndef DEMO_WIDGET_HPP\n"
              "#define DEMO_WIDGET_HPP\n"
              "#include <demo/Widget.hpp>\n"
              "namespace demo::ui {\n"
              "// Widget is not a WidgetFactory.\n"
              "class Widget final {\n"
              "public:\n"
              "    ~Widget();\n"
              "    demo::ui::Widget* next = nullptr;\n"
              "    demo::ui::Other* other = nullptr;\n"
              "    int size = 1'000;\n"
              "};\n"
              "}  // namespace demo::ui\n"
              "#endif  // DEMO_WIDGET_HPP\n");

    REQUIRE(kind_from(dir, "headers", "widget.hpp", "Widget", "source.hpp.tmpl") ==
            "#ifndef {{symbol}}_H\n"
            "#define {{symbol}}_H\n"
            "#include <demo/Widget.hpp>\n"
            "namespace {{namespace}} {\n"
            "// {{symbol}} is not a WidgetFactory.\n"
            "class {{symbol}} final {\n"
            "public:\n"
            "    ~{{symbol}}();\n"
            "    {{namespace}}::{{symbol}}* next = nullptr;\n"
            "    demo::ui::Other* other = nullptr;\n"
            "    int size = 1'000;\n"
            "};\n"
            "}  // namespace {{namespace}}\n"
            "#endif  // {{symbol}}_H\n");
    REQUIRE(tmpl::detail::read_file(dir.path() / "kind" / "CMakeLists.txt.tmpl") ==
            tmpl::read(kBuiltinsOnly, "headers", "templated-class", "CMakeLists.txt.tmpl").value());
}

TEST_CASE("a header and its .cpp become a compiled kind, whichever is named", "[tmpl][source]") {
    const std::string named = GENERATE("Widget.h", "Widget.cpp");
    const TempDir dir;
    dir.write("Widget.h", "#pragma once\nnamespace demo {\nclass Widget { Widget(); };\n}\n");
    dir.write("Widget.cpp",
              "#include \"ui/Widget.h\"\n#include \"other.h\"\n"
              "using namespace demo;\nusing namespace demo::text;\nWidget::Widget() {}\n");

    REQUIRE(kind_from(dir, "headers", named, "Widget", "source.cpp.tmpl") ==
            "#include \"{{header}}\"\n#include \"other.h\"\n"
            "using namespace {{namespace}};\nusing namespace demo::text;\n"
            "{{symbol}}::{{symbol}}() {}\n");
    REQUIRE(std::filesystem::exists(dir.path() / "kind" / "source.h.tmpl"));
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "kind" / "source.hpp.tmpl"));
    REQUIRE(tmpl::detail::read_file(dir.path() / "kind" / "CMakeLists.txt.tmpl") ==
            tmpl::read(kBuiltinsOnly, "headers", "class", "CMakeLists.txt.tmpl").value());
}

TEST_CASE("a module interface unit becomes a modules kind", "[tmpl][source]") {
    const TempDir dir;
    dir.write("counter.cppm",
              "module;\n#include <array>\nexport module demo.tools:counter;\nimport demo.base;\n"
              "export namespace demo {\nnamespace detail { struct Hidden {}; }\n"
              "class Counter { std::array<int, 2> a{{1, 2}}; };\n}\n");

    REQUIRE(kind_from(dir, "modules", "counter.cppm", "Counter", "source.cppm.tmpl") ==
            "module;\n#include <array>\nexport module {{module}};\nimport demo.base;\n"
            "export namespace {{namespace}} {\nnamespace detail { struct Hidden {}; }\n"
            "class {{symbol}} { std::array<int, 2> a{{open_braces}}1, 2}}; };\n}\n");
}

TEST_CASE("a namespace named like its symbol only changes where it is declared",
          "[tmpl][source]") {
    const TempDir dir;
    dir.write("clamp.hpp", "namespace clamp {\nint clamp(int v);\nint x = clamp::clamp(1);\n}\n");
    REQUIRE(kind_from(dir, "headers", "clamp.hpp", "clamp", "source.hpp.tmpl") ==
            "namespace {{namespace}} {\nint {{symbol}}(int v);\n"
            "int x = {{symbol}}::{{symbol}}(1);\n}\n");
}

TEST_CASE("writing a source kind removes the previous kind's source templates",
          "[tmpl][source]") {
    const TempDir dir;
    dir.write("kind/source.h.tmpl", "old");
    dir.write("kind/source.cpp.tmpl", "old");
    dir.write("kind/notes.md", "kept");
    dir.write("Widget.hpp", "class Widget {};\n");

    REQUIRE(kind_from(dir, "headers", "Widget.hpp", "Widget", "source.hpp.tmpl") ==
            "class {{symbol}} {};\n");
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "kind" / "source.h.tmpl"));
    REQUIRE_FALSE(std::filesystem::exists(dir.path() / "kind" / "source.cpp.tmpl"));
    REQUIRE(std::filesystem::exists(dir.path() / "kind" / "notes.md"));
}

TEST_CASE("detect_symbol finds what a source is about", "[tmpl][source]") {
    // The type named like the file wins over the others.
    auto got = guess("my_widget.hpp", "struct Options {};\nclass MyWidget : Options {};\n");
    REQUIRE((got.sure && got.name == "MyWidget"));
    // A function named like the file.
    got = guess("clamp.hpp", "namespace m {\nstruct Range {};\nint clamp(int v);\n}\n");
    REQUIRE((got.sure && got.name == "clamp"));
    // Otherwise the only type; forward declarations, template parameters,
    // nested types, comments, strings and macros are not candidates.
    got = guess("x.hpp",
                "#define DECL \\\n class Macro {};\n/* class Comment {}; */\n"
                "auto s = R\"x(class \" Raw {};)x\"; char q = '\"'; auto e = \"\\\"class E {\";\n"
                "class Forward;\ntemplate <class T>\n"
                "class [[nodiscard]] alignas(8) API Real { struct Nested {}; };\n");
    REQUIRE((got.sure && got.name == "Real"));
    got = guess("x.hpp", "extern \"C\" {\nenum class Color : int { red };\n}\n");
    REQUIRE((got.sure && got.name == "Color"));
    got = guess("x.hpp", "template <class T>\nconcept Small = sizeof(T) < 8;\n");
    REQUIRE((got.sure && got.name == "Small"));
    // Several candidates, or none.
    got = guess("x.hpp", "struct A {};\nstruct B {};\n");
    REQUIRE((!got.sure && got.name == "A"));
    got = guess("x.hpp", "int f();\nstruct A;\n");
    REQUIRE((!got.sure && got.name.empty()));
}

TEST_CASE("malformed sources are scanned to their end", "[tmpl][source]") {
    const std::string text = GENERATE("}} class A {}; /* open", "class A {}; auto s = \"open",
                                      "class A {}; auto s = R\"(open", "class A {}; auto s = R\"",
                                      "class A {}; \"\\", "class A {};\n#define X \\");
    CAPTURE(text);
    REQUIRE(guess("x.hpp", text).name == "A");
}

TEST_CASE("load_source refuses a file the project's family cannot use", "[tmpl][source]") {
    const TempDir dir;
    for (const auto* name : {"a.hpp", "alone.cpp", "a.txt", "impl.cppm"}) {
        dir.write(name, "module a;\n");
    }
    const auto message = [&dir](std::string_view family, std::string_view name) {
        const auto got = tmpl::load_source(family, dir.path() / name);
        REQUIRE_FALSE(got.has_value());
        return got.error().message();
    };
    REQUIRE(message("headers", "missing.hpp").contains("no such source file"));
    REQUIRE(message("headers", "").contains("no such source file"));
    REQUIRE(message("headers", "impl.cppm").contains("must be a header"));
    REQUIRE(message("headers", "a.txt").contains("must be a header"));
    REQUIRE(message("headers", "alone.cpp").contains("no header with the same name"));
    REQUIRE(message("modules", "a.hpp").contains("module interface unit"));
    REQUIRE(message("modules", "impl.cppm").contains("export module"));
}

TEST_CASE("write_source_kind reports a destination it cannot create", "[tmpl][source]") {
    const TempDir dir;
    dir.write("Widget.hpp", "class Widget {};\n");
    dir.write("blocker", "not a directory");
    const auto source = tmpl::load_source("headers", dir.path() / "Widget.hpp");
    REQUIRE(source.has_value());
    REQUIRE_FALSE(
        tmpl::write_source_kind(*source, "Widget", dir.path() / "blocker" / "sub").has_value());

    dir.write("kind/source.h.tmpl/file", "a directory in the way");
    const auto blocked = tmpl::write_source_kind(*source, "Widget", dir.path() / "kind");
    REQUIRE_FALSE(blocked.has_value());
    REQUIRE(blocked.error().message().starts_with("removing "));
}
