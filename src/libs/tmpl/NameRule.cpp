module;
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
module tmpl;

namespace tmpl {
namespace {

std::string_view trim(std::string_view s) {
    constexpr std::string_view kSpace = " \t\n\r\f\v";
    const auto first = s.find_first_not_of(kSpace);
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(kSpace) - first + 1);
}

}

std::expected<std::optional<std::string>, error::Error> name_pattern(
    const std::filesystem::path& root, std::string_view family, std::string_view kind) {
    const auto local = detail::override_path(root, kind, kNamePatternFile);
    if (std::error_code ec; !root.empty() && std::filesystem::exists(local, ec) &&
                            !detail::read_file(local).has_value()) {
        return std::unexpected(error::Error(std::format("reading {}", local.string())));
    }
    const auto content = read(root, family, kind, kNamePatternFile);
    if (!content.has_value()) {
        return std::nullopt;
    }
    const std::string_view pattern = trim(*content);
    if (pattern.empty()) {
        return std::nullopt;
    }
    return std::string(pattern);
}

std::expected<NameRule, error::Error> name_rule(const std::filesystem::path& root,
                                                std::string_view family, std::string_view kind) {
    auto pattern = name_pattern(root, family, kind);
    if (!pattern.has_value()) {
        return std::unexpected(std::move(pattern).error());
    }
    if (!pattern->has_value()) {
        return NameRule{};
    }
    try {
        return [regex = std::regex(**pattern), text = **pattern, kind = std::string(kind)](
                   std::string_view name) -> std::expected<void, error::Error> {
            if (std::regex_match(name.begin(), name.end(), regex)) {
                return {};
            }
            return std::unexpected(error::Error(std::format(
                R"("{}" does not match the name pattern of template "{}": {})", name, kind, text)));
        };
    } catch (const std::regex_error&) {
        return std::unexpected(error::Error(std::format(
            R"(template "{}" declares an invalid name pattern (not a regular expression): {})", kind,
            **pattern)));
    }
}

}
