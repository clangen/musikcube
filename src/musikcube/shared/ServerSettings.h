#pragma once

namespace musik { namespace serverprefs {
    inline constexpr char PluginName[] = "Remote Server";
    inline constexpr char PluginGuid[] = "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9";

    inline constexpr char MetadataEnabled[] = "websocket_server_enabled";
    inline constexpr char MetadataPort[] = "websocket_server_port";
    inline constexpr char AudioEnabled[] = "http_server_enabled";
    inline constexpr char AudioPort[] = "http_server_port";
    inline constexpr char UseIpv6[] = "use_ipv6";
    inline constexpr char CacheCount[] = "transcoder_cache_count";
    inline constexpr char ActiveTranscodeLimit[] = "transcoder_max_active_count";
    inline constexpr char SynchronousTranscoding[] = "transcoder_synchronous";
    inline constexpr char Password[] = "password";

    inline constexpr int DefaultMetadataPort = 7905;
    inline constexpr int DefaultAudioPort = 7906;
    inline constexpr int DefaultCacheCount = 50;
    inline constexpr int DefaultActiveTranscodeLimit = 4;
} }
