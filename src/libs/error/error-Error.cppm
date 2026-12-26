module;
#include <format>
#include <string>
#include <utility>
export module error:error;

export namespace error {

class Error {
public:
    enum class Kind {
        General,
        Abort,
        // A child program's own non-zero exit, already reported by that
        // program: exit_status() is what cup exits with, without a message.
        Exit,
    };

    Error() = default;
    explicit Error(std::string message, Kind kind = Kind::General)
        : message_(std::move(message)), kind_(kind) {}

    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    [[nodiscard]] Kind kind() const noexcept { return kind_; }

    // The process exit status this error stands for: 1, except for Kind::Exit.
    [[nodiscard]] int exit_status() const noexcept { return exit_status_; }

    [[nodiscard]] bool is(Kind kind) const noexcept { return kind_ == kind; }

    friend bool operator==(const Error& a, const Error& b) noexcept {
        return a.kind_ == b.kind_ && a.message_ == b.message_ &&
               a.exit_status_ == b.exit_status_;
    }

    friend Error exit_error(int status);

private:
    std::string message_;
    Kind kind_ = Kind::General;
    int exit_status_ = 1;
};

[[nodiscard]] Error exit_error(int status) {
    Error e(std::format("exit status {}", status), Error::Kind::Exit);
    e.exit_status_ = status;
    return e;
}

[[nodiscard]] bool is_exit(const Error& e) noexcept {
    return e.is(Error::Kind::Exit);
}

[[nodiscard]] Error abort_error() {
    return Error("aborted", Error::Kind::Abort);
}

[[nodiscard]] bool is_abort(const Error& e) noexcept {
    return e.is(Error::Kind::Abort);
}

}
