module;
#include <expected>
#include <span>
#include <string>
#include <string_view>
export module cmd:task;

export import error;

// Declarations only, defined in Task.cpp: the definitions import project,
// core and ui, none of which this interface partition needs to expose.
export namespace cmd {

// kTaskNamesFlag makes `cup task` print bare task names, one per line: what
// the completion scripts call. No task can be named like it, since a task
// name never starts with '-'.
inline constexpr std::string_view kTaskNamesFlag = "--names";

// run_task handles `cup task [name] [args...]`: with no name it lists the
// tasks cup.toml declares; otherwise it runs the named task's command through
// the platform's shell from the project root, args appended. A task that
// exits non-zero comes back as error::exit_error, so cup exits the same way.
[[nodiscard]] std::expected<void, error::Error> run_task(std::span<const std::string> args);

}
