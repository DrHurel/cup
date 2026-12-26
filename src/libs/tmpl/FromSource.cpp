module;
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
module tmpl;

namespace tmpl {
namespace {

constexpr std::array<std::string_view, 6> kModuleExtensions{".cppm", ".ixx",  ".mpp",
                                                            ".ccm",  ".cxxm", ".c++m"};
constexpr std::array<std::string_view, 4> kHeaderExtensions{".hpp", ".h", ".hh", ".hxx"};
constexpr std::array<std::string_view, 3> kDefinitionExtensions{".cpp", ".cc", ".cxx"};
constexpr std::array<std::string_view, 4> kSourceTemplates{"source.cppm.tmpl", "source.hpp.tmpl",
                                                           "source.h.tmpl", "source.cpp.tmpl"};

bool is_ident_char(char c) {
    return c == '_' || std::isalnum(static_cast<unsigned char>(c)) != 0;
}

bool is_ident_start(char c) {
    return is_ident_char(c) && std::isdigit(static_cast<unsigned char>(c)) == 0;
}

bool is_space(char c) {
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

// --- Scanning -------------------------------------------------------------

struct Token {
    std::string_view text;
    std::size_t pos = 0;
    bool ident = false;
};

struct Lexed {
    std::vector<Token> tokens;                 // code only: no comment, no directive
    std::vector<std::string_view> directives;  // whole preprocessor lines
};

std::size_t end_of_line(std::string_view s, std::size_t pos) {
    return std::min(s.find('\n', pos), s.size());
}

// end_of_directive is the end of the preprocessor line at pos, including its
// backslash-continued lines.
std::size_t end_of_directive(std::string_view s, std::size_t pos) {
    std::size_t end = end_of_line(s, pos);
    while (end < s.size()) {
        const std::size_t last = end > pos && s[end - 1] == '\r' ? end - 1 : end;
        if (last == pos || s[last - 1] != '\\') {
            break;
        }
        end = end_of_line(s, end + 1);
    }
    return end;
}

// end_of_quoted is the end of the string or character literal opening at pos.
// An unterminated one stops at the end of its line.
std::size_t end_of_quoted(std::string_view s, std::size_t pos) {
    const char quote = s[pos];
    std::size_t i = pos + 1;
    while (i < s.size() && s[i] != '\n') {
        if (s[i] == quote) {
            return i + 1;
        }
        i += s[i] == '\\' ? 2 : 1;
    }
    return std::min(i, s.size());
}

// end_of_raw_string is the end of the raw string whose opening quote is at pos.
std::size_t end_of_raw_string(std::string_view s, std::size_t pos) {
    const std::size_t paren = s.find('(', pos);
    if (paren == std::string_view::npos) {
        return s.size();
    }
    const std::string closing = std::format("){}\"", s.substr(pos + 1, paren - pos - 1));
    const std::size_t end = s.find(closing, paren);
    return end == std::string_view::npos ? s.size() : end + closing.size();
}

std::size_t end_of_word(std::string_view s, std::size_t pos) {
    while (pos < s.size() && is_ident_char(s[pos])) {
        ++pos;
    }
    return pos;
}

// end_of_number also takes the digit separators, whose quotes would otherwise
// open a character literal.
std::size_t end_of_number(std::string_view s, std::size_t pos) {
    while (pos < s.size() && (is_ident_char(s[pos]) || s[pos] == '.' || s[pos] == '\'')) {
        ++pos;
    }
    return pos;
}

bool is_raw_prefix(std::string_view word) {
    return word == "R" || word == "LR" || word == "uR" || word == "UR" || word == "u8R";
}

// end_of_comment is the end of the comment at pos, or pos if none starts there.
std::size_t end_of_comment(std::string_view s, std::size_t pos) {
    const std::string_view rest = s.substr(pos);
    if (rest.starts_with("//")) {
        return end_of_line(s, pos);
    }
    if (rest.starts_with("/*")) {
        const std::size_t close = s.find("*/", pos + 2);
        return close == std::string_view::npos ? s.size() : close + 2;
    }
    return pos;
}

// end_of_token is the end of the code token at pos.
std::size_t end_of_token(std::string_view s, std::size_t pos) {
    if (is_ident_start(s[pos])) {
        const std::size_t end = end_of_word(s, pos);
        const bool raw = end < s.size() && s[end] == '"' && is_raw_prefix(s.substr(pos, end - pos));
        return raw ? end_of_raw_string(s, end) : end;
    }
    if (is_ident_char(s[pos])) {
        return end_of_number(s, pos);
    }
    if (s[pos] == '"' || s[pos] == '\'') {
        return end_of_quoted(s, pos);
    }
    return pos + 1;
}

Lexed lex(std::string_view s) {
    Lexed out;
    bool line_start = true;
    std::size_t pos = 0;
    while (pos < s.size()) {
        if (is_space(s[pos])) {
            line_start = line_start || s[pos] == '\n';
            ++pos;
            continue;
        }
        if (const std::size_t end = end_of_comment(s, pos); end != pos) {
            pos = end;
            continue;
        }
        if (line_start && s[pos] == '#') {
            const std::size_t end = end_of_directive(s, pos);
            out.directives.push_back(s.substr(pos, end - pos));
            pos = end;
            continue;
        }
        line_start = false;
        const std::size_t end = end_of_token(s, pos);
        const std::string_view text = s.substr(pos, end - pos);
        out.tokens.push_back({text, pos, is_ident_start(text.front()) && !text.ends_with('"')});
        pos = end;
    }
    return out;
}

std::string_view text_at(const std::vector<Token>& tokens, std::size_t i) {
    return i < tokens.size() ? tokens[i].text : std::string_view{};
}

bool ident_at(const std::vector<Token>& tokens, std::size_t i) {
    return i < tokens.size() && tokens[i].ident;
}

// --- Declarations ---------------------------------------------------------

struct Scope {
    bool transparent = false;  // a namespace, `export {` or `extern "C" {`
    std::string name;          // a named namespace's name
};

struct Declared {
    std::string_view name;
    std::string outer_namespace;
};

struct Declarations {
    std::vector<Declared> types;   // at namespace scope, declaration order
    std::vector<Declared> idents;  // every identifier at namespace scope
    std::vector<std::string_view> called;  // those followed by "(": functions
};

// namespace_name reads the name of the `namespace a::b {` whose keyword is at
// i. Empty for an anonymous namespace or an alias.
std::string namespace_name(const std::vector<Token>& tokens, std::size_t i) {
    std::string name;
    for (++i; ident_at(tokens, i) || text_at(tokens, i) == ":"; ++i) {
        name += tokens[i].text;
    }
    return text_at(tokens, i) == "{" ? name : std::string{};
}

// skip_attributes moves past any [[...]] and alignas(...) at i.
std::size_t skip_attributes(const std::vector<Token>& tokens, std::size_t i) {
    while (text_at(tokens, i) == "[" || text_at(tokens, i) == "alignas") {
        if (text_at(tokens, i) == "alignas") {
            ++i;
        }
        int depth = 0;
        do {
            const std::string_view t = text_at(tokens, i);
            if (t == "[" || t == "(") {
                ++depth;
            } else if (t == "]" || t == ")") {
                --depth;
            }
            ++i;
        } while (depth > 0 && i < tokens.size());
    }
    return i;
}

// type_defined_at names the type defined by the class/struct/union/enum/concept
// keyword at i. Empty for anything else: a forward declaration, a template
// parameter, a specialization.
std::string_view type_defined_at(const std::vector<Token>& tokens, std::size_t i) {
    const std::string_view key = text_at(tokens, i);
    if (key != "class" && key != "struct" && key != "union" && key != "enum" && key != "concept") {
        return {};
    }
    ++i;
    if (key == "enum" && (text_at(tokens, i) == "class" || text_at(tokens, i) == "struct")) {
        ++i;
    }
    i = skip_attributes(tokens, i);
    // `class MYLIB_API Widget`: the name is the last identifier.
    while (ident_at(tokens, i) && ident_at(tokens, i + 1) && text_at(tokens, i + 1) != "final") {
        ++i;
    }
    if (!ident_at(tokens, i)) {
        return {};
    }
    const std::string_view next = text_at(tokens, i + 1);
    const bool defined = key == "concept" ? next == "="
                                          : next == "{" || next == "final" ||
                                                (next == ":" && text_at(tokens, i + 2) != ":");
    return defined ? tokens[i].text : std::string_view{};
}

Scope scope_opened_at(const std::vector<Token>& tokens, std::size_t i, std::string pending) {
    if (!pending.empty()) {
        return {.transparent = true, .name = std::move(pending)};
    }
    const std::string_view before = i > 0 ? tokens[i - 1].text : std::string_view{};
    return {.transparent = before == "export" || before == "namespace" || before.starts_with('"'),
            .name = {}};
}

Declarations declarations(const std::vector<Token>& tokens) {
    Declarations out;
    std::vector<Scope> scopes;
    std::string pending;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const Token& token = tokens[i];
        if (token.text == "{") {
            scopes.push_back(scope_opened_at(tokens, i, std::exchange(pending, {})));
            continue;
        }
        if (token.text == "}") {
            if (!scopes.empty()) {
                scopes.pop_back();
            }
            continue;
        }
        if (!token.ident || !std::ranges::all_of(scopes, &Scope::transparent)) {
            continue;
        }
        if (token.text == "namespace") {
            pending = namespace_name(tokens, i);
            // Its name is no identifier of its own, even when the component
            // shares it.
            while (!pending.empty() && text_at(tokens, i + 1) != "{") {
                ++i;
            }
            continue;
        }
        const auto named = std::ranges::find_if(scopes, [](const Scope& s) { return !s.name.empty(); });
        const std::string outer = named == scopes.end() ? std::string{} : named->name;
        // The `class` of an `enum class` was read along with the enum.
        const bool scoped_enum = i > 0 && tokens[i - 1].text == "enum";
        if (const std::string_view type = type_defined_at(tokens, i);
            !type.empty() && !scoped_enum) {
            out.types.push_back({type, outer});
        }
        out.idents.push_back({token.text, outer});
        if (text_at(tokens, i + 1) == "(") {
            out.called.push_back(token.text);
        }
    }
    return out;
}

struct ModuleName {
    std::size_t pos = 0;
    std::size_t size = 0;
};

// exported_module locates the name in `export module <name>;`.
std::optional<ModuleName> exported_module(const std::vector<Token>& tokens) {
    for (std::size_t i = 0; i + 2 < tokens.size(); ++i) {
        if (tokens[i].text != "export" || tokens[i + 1].text != "module" || !tokens[i + 2].ident) {
            continue;
        }
        std::size_t last = i + 2;
        while (ident_at(tokens, last + 1) || text_at(tokens, last + 1) == "." ||
               text_at(tokens, last + 1) == ":") {
            ++last;
        }
        const std::size_t pos = tokens[i + 2].pos;
        return ModuleName{pos, tokens[last].pos + tokens[last].text.size() - pos};
    }
    return std::nullopt;
}

// directive_word returns the word after `#<name>`, or "" for another directive.
std::string_view directive_word(std::string_view directive, std::string_view name) {
    const auto skip_spaces = [&directive](std::size_t i) {
        while (i < directive.size() && is_space(directive[i])) {
            ++i;
        }
        return i;
    };
    const std::size_t at = skip_spaces(1);
    const std::size_t end = end_of_word(directive, at);
    if (directive.substr(at, end - at) != name) {
        return {};
    }
    const std::size_t word = skip_spaces(end);
    return directive.substr(word, end_of_word(directive, word) - word);
}

// include_guard returns the macro of a leading `#ifndef X` / `#define X`.
std::string_view include_guard(const std::vector<std::string_view>& directives) {
    if (directives.size() < 2) {
        return {};
    }
    const std::string_view guard = directive_word(directives[0], "ifndef");
    return directive_word(directives[1], "define") == guard ? guard : std::string_view{};
}

// --- Substitution ---------------------------------------------------------

struct Names {
    std::string_view symbol;
    std::string namespace_;
    std::string_view guard;
    std::string header;  // the header's file name, in a definition file only
};

// word_at reports whether text has word at pos, ending at a word boundary.
bool word_at(std::string_view text, std::size_t pos, std::string_view word) {
    return !word.empty() && text.substr(pos).starts_with(word) &&
           end_of_word(text, pos + word.size()) == pos + word.size();
}

// is_component_namespace reports whether the namespace name at pos is the
// component's own: the one it declares, or the qualification of its symbol.
// Any other `ns::` is left alone, since it names something the new component
// does not define.
bool is_component_namespace(std::string_view text, std::size_t pos, const Names& names,
                            std::string_view previous, std::string_view before_previous) {
    if (!word_at(text, pos, names.namespace_)) {
        return false;
    }
    const std::string_view after = text.substr(pos + names.namespace_.size());
    if (previous == "namespace") {
        return before_previous != "using" || !after.starts_with("::");
    }
    return names.namespace_ != names.symbol && after.starts_with("::") &&
           word_at(after, 2, names.symbol);
}

// own_include reports whether line includes the component's own header.
bool own_include(std::string_view line, std::string_view header) {
    if (header.empty()) {
        return false;
    }
    const std::size_t open = line.find('"');
    const std::size_t close = line.rfind('"');
    if (open == std::string_view::npos || close == open) {
        return false;
    }
    const std::string_view path = line.substr(open + 1, close - open - 1);
    return path.substr(path.rfind('/') + 1) == header;
}

// include_line returns the #include line at pos, or "" if there is none.
std::string_view include_line(std::string_view text, std::size_t pos) {
    if (text[pos] != '#') {
        return {};
    }
    const std::string_view line = text.substr(pos, end_of_line(text, pos) - pos);
    std::size_t word = 1;
    while (word < line.size() && is_space(line[word])) {
        ++word;
    }
    return word_at(line, word, "include") ? line : std::string_view{};
}

// placeholders rewrites text with the component's names replaced. It works on
// words rather than tokens, so comments and strings follow the code.
std::string placeholders(std::string_view text, const Names& names,
                         std::optional<ModuleName> module_name) {
    std::string out;
    out.reserve(text.size());
    std::string_view previous;
    std::string_view before_previous;
    std::size_t pos = 0;
    while (pos < text.size()) {
        if (module_name.has_value() && pos == module_name->pos) {
            out += "{{module}}";
            pos += module_name->size;
        } else if (text.substr(pos).starts_with("{{")) {
            out += kOpenBraces;
            pos += 2;
        } else if (const auto line = include_line(text, pos); !line.empty()) {
            out += own_include(line, names.header) ? std::string_view{"#include \"{{header}}\""} : line;
            pos += line.size();
        } else if (!is_ident_char(text[pos])) {
            if (!is_space(text[pos])) {
                before_previous = std::exchange(previous, {});
            }
            out += text[pos];
            ++pos;
        } else if (is_component_namespace(text, pos, names, previous, before_previous)) {
            out += "{{namespace}}";
            pos += names.namespace_.size();
            before_previous = std::exchange(previous, {});
        } else {
            const std::size_t end = end_of_word(text, pos);
            const std::string_view word = text.substr(pos, end - pos);
            if (word == names.symbol) {
                out += "{{symbol}}";
            } else if (word == names.guard) {
                out += "{{symbol}}_H";
            } else {
                out += word;
            }
            before_previous = std::exchange(previous, word);
            pos = end;
        }
    }
    return out;
}

// --- Files ----------------------------------------------------------------

template <typename Extensions>
bool has_extension(const std::filesystem::path& file, const Extensions& extensions) {
    return std::ranges::contains(extensions, file.extension().string());
}

// sibling returns the file next to file that has its stem and one of
// extensions, or an empty path.
template <typename Extensions>
std::filesystem::path sibling(const std::filesystem::path& file, const Extensions& extensions) {
    for (const std::string_view extension : extensions) {
        std::filesystem::path candidate = file;
        candidate.replace_extension(extension);
        if (std::error_code ec; std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

std::expected<std::string, error::Error> read_source(const std::filesystem::path& file) {
    return error::require(detail::read_file(file), std::format("reading {}", file.string()));
}

// locate fills in source's paths from the file the user named.
std::expected<void, error::Error> locate(ComponentSource& source,
                                         const std::filesystem::path& file) {
    if (source.family == "modules") {
        if (!has_extension(file, kModuleExtensions)) {
            return std::unexpected(error::Error(std::format(
                "{}: this project's libraries are modules, so the source must be a module "
                "interface unit (.cppm)",
                file.string())));
        }
        source.interface_path = file;
        return {};
    }
    if (has_extension(file, kHeaderExtensions)) {
        source.interface_path = file;
        source.definition_path = sibling(file, kDefinitionExtensions);
        return {};
    }
    if (!has_extension(file, kDefinitionExtensions)) {
        return std::unexpected(error::Error(std::format(
            "{}: this project's libraries are headers, so the source must be a header (.hpp, .h) "
            "or a .cpp next to its header",
            file.string())));
    }
    source.definition_path = file;
    source.interface_path = sibling(file, kHeaderExtensions);
    if (source.interface_path.empty()) {
        return std::unexpected(
            error::Error(std::format("{}: no header with the same name next to it", file.string())));
    }
    return {};
}

// normalized drops case and separators, so my_widget.hpp matches MyWidget.
std::string normalized(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return out;
}

std::expected<void, error::Error> remove_stale(const std::filesystem::path& dst) {
    for (const std::string_view name : kSourceTemplates) {
        std::error_code ec;
        std::filesystem::remove(dst / name, ec);
        if (ec) {
            return std::unexpected(error::Error(
                std::format("removing {}: {}", (dst / name).string(), ec.message())));
        }
    }
    return {};
}

}  // namespace

std::expected<ComponentSource, error::Error> load_source(std::string_view family,
                                                         const std::filesystem::path& file) {
    if (std::error_code ec; !std::filesystem::is_regular_file(file, ec)) {
        return std::unexpected(error::Error(std::format("no such source file: {}", file.string())));
    }
    ComponentSource source;
    source.family = std::string(family);
    if (auto located = locate(source, file); !located.has_value()) {
        return std::unexpected(std::move(located).error());
    }

    auto text = read_source(source.interface_path);
    if (!text.has_value()) {
        return std::unexpected(std::move(text).error());
    }
    source.interface_text = *std::move(text);
    if (!source.definition_path.empty()) {
        auto definition = read_source(source.definition_path);
        if (!definition.has_value()) {
            return std::unexpected(std::move(definition).error());
        }
        source.definition_text = *std::move(definition);
    }

    if (family == "modules" && !exported_module(lex(source.interface_text).tokens).has_value()) {
        return std::unexpected(error::Error(
            std::format("{}: no `export module <name>;` declaration", file.string())));
    }
    return source;
}

SymbolGuess detect_symbol(const ComponentSource& source) {
    const Lexed lexed = lex(source.interface_text);
    const Declarations found = declarations(lexed.tokens);
    const std::string stem = normalized(source.stem());
    const auto matches = [&stem](std::string_view name) { return normalized(name) == stem; };

    if (const auto it = std::ranges::find_if(found.types, matches, &Declared::name);
        it != found.types.end()) {
        return {.name = std::string(it->name), .sure = true};
    }
    if (const auto it = std::ranges::find_if(found.called, matches); it != found.called.end()) {
        return {.name = std::string(*it), .sure = true};
    }
    if (found.types.empty()) {
        return {};
    }
    return {.name = std::string(found.types.front().name), .sure = found.types.size() == 1};
}

bool has_identifier(const ComponentSource& source, std::string_view name) {
    const Lexed lexed = lex(source.interface_text);
    return std::ranges::any_of(lexed.tokens,
                               [name](const Token& t) { return t.ident && t.text == name; });
}

std::expected<void, error::Error> write_source_kind(const ComponentSource& source,
                                                    std::string_view symbol,
                                                    const std::filesystem::path& dst) {
    const Lexed lexed = lex(source.interface_text);
    const Declarations found = declarations(lexed.tokens);
    Names names{.symbol = symbol,
                .namespace_ = {},
                .guard = include_guard(lexed.directives),
                .header = {}};
    // The definition of a type says best where it lives: an earlier mention
    // may be a forward declaration or a friend from another namespace.
    for (const auto* list : {&found.types, &found.idents}) {
        if (const auto it = std::ranges::find(*list, symbol, &Declared::name); it != list->end()) {
            names.namespace_ = it->outer_namespace;
            break;
        }
    }

    const bool modules = source.family == "modules";
    const bool compiled = source.definition_text.has_value();
    std::vector<std::pair<std::string_view, std::string>> files;
    const std::string_view header_template = compiled ? "source.h.tmpl" : "source.hpp.tmpl";
    files.emplace_back(modules ? "source.cppm.tmpl" : header_template,
                       placeholders(source.interface_text, names,
                                    modules ? exported_module(lexed.tokens) : std::nullopt));
    if (compiled) {
        names.header = source.interface_path.filename().string();
        files.emplace_back("source.cpp.tmpl",
                           placeholders(*source.definition_text, names, std::nullopt));
    }
    // The build file only depends on the shape of the component, so it comes
    // from the built-in kind that has the same one.
    const std::string_view shape = modules || compiled ? "class" : "templated-class";
    auto cmake = read({}, source.family, shape, "CMakeLists.txt.tmpl");
    if (!cmake.has_value()) {
        return std::unexpected(std::move(cmake).error());
    }
    files.emplace_back("CMakeLists.txt.tmpl", *std::move(cmake));

    return detail::create_dir(dst)
        .and_then([&dst] { return remove_stale(dst); })
        .and_then([&dst, &files] {
            return error::for_each(files, [&dst](const auto& file) {
                return detail::write_file(dst / file.first, file.second);
            });
        });
}

}
