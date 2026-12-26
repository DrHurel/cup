module;
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
export module tmpl:name_rule;

export import error;

// Declarations only, defined in NameRule.cpp: that keeps <regex> out of tmpl's
// BMI.
export namespace tmpl {

// kNamePatternFile, inside a kind's directory, declares the regular expression
// (ECMAScript syntax) the whole name of a component of that kind must match.
inline constexpr std::string_view kNamePatternFile = "name.pattern";

// NameRule accepts a component name or explains why it is refused. An empty
// one means the kind declares no pattern. Its signature matches ui::Validator.
using NameRule = std::function<std::expected<void, error::Error>(std::string_view)>;

// name_pattern returns the pattern kind declares, surrounding whitespace
// trimmed, or nullopt when it has no pattern file or a blank one. A project's
// pattern file that exists but can't be read is an error: the convention must
// not be dropped silently.
[[nodiscard]] std::expected<std::optional<std::string>, error::Error> name_pattern(
    const std::filesystem::path& root, std::string_view family, std::string_view kind);

// name_rule compiles the pattern kind declares; an error naming the kind and
// the pattern when it is not a valid regular expression.
[[nodiscard]] std::expected<NameRule, error::Error> name_rule(const std::filesystem::path& root,
                                                              std::string_view family,
                                                              std::string_view kind);

}
