module;
#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <vector>
module cmd;

import core;
import project;
import ui;

namespace cmd {
namespace {

void list_tasks(const std::vector<project::Task>& tasks) {
    if (tasks.empty()) {
        ui::emit_line("no tasks declared (add a [[task]] with a name and a command to cup.toml)");
        return;
    }
    std::size_t width = 0;
    for (const auto& task : tasks) {
        width = std::max(width, task.name.size());
    }
    for (const auto& task : tasks) {
        ui::emit_line(task.description.empty()
                          ? std::format("  {}", task.name)
                          : std::format("  {:<{}}  {}", task.name, width, task.description));
    }
}

error::Error unknown_task(const std::string& name, const std::vector<project::Task>& tasks) {
    if (tasks.empty()) {
        return error::Error(
            std::format("no such task \"{}\" (cup.toml declares no tasks)", name));
    }
    std::string available;
    for (const auto& task : tasks) {
        available += available.empty() ? "" : ", ";
        available += task.name;
    }
    return error::Error(std::format("no such task \"{}\" (available: {})", name, available));
}

}  // namespace

std::expected<void, error::Error> run_task(std::span<const std::string> args) {
    const auto proj = project::find();
    if (!proj.has_value()) {
        return std::unexpected(proj.error());
    }
    const auto& tasks = proj->config.tasks;

    if (args.empty()) {
        list_tasks(tasks);
        return {};
    }
    if (args[0] == kTaskNamesFlag) {
        for (const auto& task : tasks) {
            ui::emit_line(task.name);
        }
        return {};
    }

    const auto it = std::ranges::find(tasks, args[0], &project::Task::name);
    if (it == tasks.end()) {
        return std::unexpected(unknown_task(args[0], tasks));
    }
    // No "run ..." status line, unlike run_shell: the task's output is the
    // command's, as is.
    const auto status = core::run_shell_command(proj->root, it->command, args.subspan(1));
    if (!status.has_value()) {
        return std::unexpected(status.error());
    }
    if (*status != 0) {
        return std::unexpected(error::exit_error(*status));
    }
    return {};
}

}
