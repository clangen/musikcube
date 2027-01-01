#pragma once

#include <musikcore/library.h>
#include <musikcore/api-impl/common/primitives.h>

namespace musik { namespace core { namespace ffi {
    inline bool readRemoteSessionOptions(const mc_remote_session_options* input, mc_remote_session_options& options) {
        if (!input || input->struct_size < offsetof(mc_remote_session_options, http_tls_allow_untrusted_certificate)) {
            return false;
        }

        options.host = input->host;
        options.password = input->password;
        options.websocket_port = input->websocket_port;
        options.http_port = input->http_port;
        options.websocket_tls = input->websocket_tls;
        options.http_tls = input->http_tls;
        options.http_tls_allow_untrusted_certificate =
            read_option(input, &mc_remote_session_options::http_tls_allow_untrusted_certificate,
                offsetof(mc_remote_session_options, http_tls_allow_untrusted_certificate));
        options.max_pending_queries = read_option(input, &mc_remote_session_options::max_pending_queries,
            offsetof(mc_remote_session_options, max_pending_queries));
        options.transcode_mode = read_option(
            input, &mc_remote_session_options::transcode_mode, offsetof(mc_remote_session_options, transcode_mode));
        options.transcoder_format = read_option(input, &mc_remote_session_options::transcoder_format,
            offsetof(mc_remote_session_options, transcoder_format));
        options.transcoder_bitrate_kbps = read_option(input, &mc_remote_session_options::transcoder_bitrate_kbps,
            offsetof(mc_remote_session_options, transcoder_bitrate_kbps));
        return true;
    }
} } }
