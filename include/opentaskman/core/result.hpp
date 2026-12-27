#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <type_traits>
#include <system_error>
#include <utility>
#include <variant>

namespace opentaskman::core {

/** Portable errors for provider operations. Match on the code, rather than the diagnostic. */
enum class ErrorCode {
    unsupported,
    temporarily_unavailable,
    permission_denied,
    not_found,
    process_exited,
    identity_mismatch,
    system_failure,
    stale_data,
    invalid_argument
};

/** The native error is optional and retains its originating error category. */
struct Error {
    ErrorCode code; ///< Portable reason.
    std::string detail; ///< Optional diagnostic text.
    std::error_code native_error{}; ///< Native diagnostic, when available.
};

/** An operation returns either a value or an error. Pointer accessors return null
 *  for the inactive alternative. The payload must be nothrow move-constructible
 *  so that changing alternatives cannot leave the result empty.
 */
template<class T>
class [[nodiscard]] Result {
public:
    static_assert(std::is_nothrow_move_constructible_v<T>);

    /** Creates a successful result. */
    static Result success(T value) { return Result(std::in_place_index<0>, std::move(value)); }
    /** Creates a result carrying the provided error. */
    static Result failure(Error error) { return Result(std::in_place_index<1>, std::move(error)); }

    /** True when the operation succeeded. */
    [[nodiscard]] explicit operator bool() const noexcept { return value() != nullptr; }
    /** Returns a mutable payload pointer, or null on failure. */
    [[nodiscard]] T* value() noexcept { return std::get_if<0>(&storage_); }
    /** Returns a payload pointer, or null on failure. */
    [[nodiscard]] const T* value() const noexcept { return std::get_if<0>(&storage_); }
    /** Returns the error pointer, or null on success. */
    [[nodiscard]] const Error* error() const noexcept { return std::get_if<1>(&storage_); }

private:
    template<std::size_t Index, class U>
    Result(std::in_place_index_t<Index> tag, U&& value) : storage_(tag, std::forward<U>(value)) {}

    std::variant<T, Error> storage_;
};

/** Result of an operation with no success payload. */
template<>
class [[nodiscard]] Result<void> {
public:
    /** Creates a successful result. */
    static Result success() { return Result(std::nullopt); }
    /** Creates a result carrying the provided error. */
    static Result failure(Error error) { return Result(std::move(error)); }

    /** True when the operation succeeded. */
    [[nodiscard]] explicit operator bool() const noexcept { return !error_; }
    /** Returns the error pointer, or null on success. */
    [[nodiscard]] const Error* error() const noexcept { return error_ ? &*error_ : nullptr; }

private:
    explicit Result(std::optional<Error> error) : error_(std::move(error)) {}

    std::optional<Error> error_;
};

} // namespace opentaskman::core
