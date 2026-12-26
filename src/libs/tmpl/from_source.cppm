module;
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
export module tmpl:from_source;

export import error;

// Turns existing C++ sources into a template kind (`cup template new --from`).
// Declarations only, defined in FromSource.cpp.
export namespace tmpl {

// kOpenBraces stands for a literal "{{" in a template: scaffold::render
// expands it last, so C++ such as `std::array<int, 2> a{{1, 2}};` is not
// mistaken for a placeholder.
inline constexpr std::string_view kOpenBraces = "{{open_braces}}";

// ComponentSource is the source of one component: a module interface unit
// (modules family), or a header and, for a compiled component, its definition
// file (headers family).
struct ComponentSource {
    std::string family;
    std::filesystem::path interface_path;
    std::string interface_text;
    std::filesystem::path definition_path;  // empty when there is none
    std::optional<std::string> definition_text;

    [[nodiscard]] std::string stem() const { return interface_path.stem().string(); }
};

// load_source reads the component file belongs to and checks that it suits
// family. In the headers family, a header and a definition file with the same
// stem in the same directory form a pair, whichever of the two file names.
[[nodiscard]] std::expected<ComponentSource, error::Error> load_source(
    std::string_view family, const std::filesystem::path& file);

// SymbolGuess is the name a component source seems to be about. sure is false
// when several types are equally likely, or (name empty) when none was found.
struct SymbolGuess {
    std::string name;
    bool sure = false;
};

[[nodiscard]] SymbolGuess detect_symbol(const ComponentSource& source);

// has_identifier reports whether name is used as an identifier in source.
[[nodiscard]] bool has_identifier(const ComponentSource& source, std::string_view name);

// write_source_kind writes source as a template kind into dst, with symbol,
// the namespace around it, the module name and the header's own name replaced
// by their placeholders. Source templates a previous kind left in dst are
// removed, since they would take part in the new kind.
[[nodiscard]] std::expected<void, error::Error> write_source_kind(
    const ComponentSource& source, std::string_view symbol, const std::filesystem::path& dst);

}
