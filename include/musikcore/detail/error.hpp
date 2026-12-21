#ifndef MUSIKCORE_DETAIL_ERROR_HPP
#define MUSIKCORE_DETAIL_ERROR_HPP

#include <musikcore/abi.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace musik { namespace core { namespace api {
    /** @ingroup cpp_context
     * Exception for wrapper construction or rejected request submission. Catch
     * this for synchronous failures. Accepted requests report status in their
     * callbacks. Copyable and movable, with an owned diagnostic message.
     */
    class Error : public std::runtime_error {
    public:
        explicit Error(mc_result result, std::string_view message = {})
            : std::runtime_error(message.empty()
                ? "musikcore error " + std::to_string(result) : std::string(message)),
              resultCode(result) {}

        Error(const Error& other) = default;
        Error &operator=(const Error& other) = default;
        Error(Error&& other) noexcept = default;
        Error &operator=(Error&& other) noexcept = default;

        /**
         * Return the C API result code that caused the exception.
         * @thread_any
         */
        mc_result Result() const noexcept { return resultCode; }

    private:
        mc_result resultCode;
    };
} } }

#endif
