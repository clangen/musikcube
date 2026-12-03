#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace ev {
    struct loop_ref;
}

namespace ipc {
    struct Reply {
        bool success;
        std::string text;
    };

    /* delivers requests on the supplied event loop until the listener goes out of scope. */
    class Listener {
    public:
        using Handler = std::function<Reply(std::string_view)>;

        Listener(ev::loop_ref loop, Handler onRequest);
        ~Listener();
        Listener(const Listener&) = delete;
        Listener& operator=(const Listener&) = delete;

    private:
        struct State;
        std::unique_ptr<State> state;
    };

    Reply sendRequest(pid_t pid, std::string_view request);
}
