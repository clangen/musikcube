#include "../../support/PluginTestDispatcher.h"
#include <set>
#include <musikcore/common/Filesystem.h>
#include <filesystem>
#include <musikcore/api-impl/plugin/AudioScratchBuffers.h>
#include <musikcore/api-impl/plugin/PluginRegistry.h>
#include <musikcore/io/LocalFileSource.h>
#include <musikcore/plugin/media.h>
#include <musikcore/plugin/settings.h>
#include <musikcore/plugin/tag.h>

#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <numbers>

namespace fs = std::filesystem;
namespace scratch = musik::core::ffi::audio_scratch_buffers;
using musik::core::ffi::PluginRegistry;

namespace {
    struct CapturedTags {
        std::map<std::string, std::string> values;
        std::set<std::string> genres;
        std::vector<uint8_t> artwork;
        mc_replay_gain_values gain = MC_REPLAY_GAIN_VALUES_DEFAULT;
    };

    /* capture the fields that the real reader writes for a tagged WAV file. */
    mc_result MC_CALL captureTag(void* context, mc_string_view key, mc_string_view value) {
        if (std::string_view(key.data, key.length) == "genre") {
            static_cast<CapturedTags*>(context)->genres.emplace(value.data, value.length);
        }
        auto& tags = static_cast<CapturedTags*>(context)->values;
        tags[std::string(key.data, key.length)] = std::string(value.data, value.length);
        return MC_OK;
    }

    mc_result MC_CALL hasTag(void* context, mc_string_view key, uint32_t* present) {
        const auto& tags = static_cast<CapturedTags*>(context)->values;
        *present = tags.count(std::string(key.data, key.length)) != 0;
        return MC_OK;
    }

    /* failures remain visible in release builds. each scenario owns a fresh
    registry and temporary directory so copies cannot share codec state. */
    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "codec provider: %s\n", what);
            std::abort();
        }
    }

    /* track one proves the virtual URI survives the nested open. */
    std::vector<char> silentNsf() {
        /* init stores the track number at an unmapped address (STA $5000).
        debug builds of GME print this write over the TUI. play skips straight
        to the shared return instruction (RTS) so the track stays silent. */
        constexpr unsigned char program[] = { 0x8d, 0x00, 0x50, 0x60 };
        constexpr size_t headerSize = 128;
        std::vector<char> bytes(headerSize + sizeof(program));
        std::memcpy(bytes.data(), "NESM\x1a", 5);
        bytes[5] = 1;
        bytes[6] = 2;
        bytes[7] = 1;
        for (size_t highByte : { 9, 11, 13 }) {
            bytes[highByte] = static_cast<char>(0x80);
        }
        bytes[12] = sizeof(program) - 1;
        bytes[110] = 0x1a;
        bytes[111] = 0x41;
        std::memcpy(bytes.data() + headerSize, program, sizeof(program));
        return bytes;
    }

    /* an empty four-channel ProTracker pattern is a valid module with one
    subsong. the negative case asks for a second one that does not exist. */
    std::vector<char> silentMod() {
        std::vector<char> bytes(1084 + 64 * 4 * 4);
        bytes[950] = 1;
        std::memcpy(bytes.data() + 1080, "M.K.", 4);
        return bytes;
    }

    /* 1200 stereo frames force a short second GME block after the usual 1024.
    the legacy conversion wrote the full block even for a shorter destination. */
    mc_result MC_CALL readNumber(void*, const char* key, double fallback, double* result) {
        *result = std::string_view(key) == "default_track_length_secs" ? 0.025 : fallback;
        return MC_OK;
    }

    /* one second of mono PCM at a quarter of full scale. write every word
    little-endian, including the RIFF lengths, independent of host byte order. */
    void writeWave(const fs::path& path, bool streaming = false) {
        constexpr unsigned rate = 32000;
        std::ofstream out(path, std::ios::binary);
        const auto word = [&](uint32_t value, size_t bytes) {
            for (size_t i = 0; i < bytes; ++i) {
                out.put(static_cast<char>(value >> (i * 8)));
            }
        };
        out.write("RIFF", 4);
        word(streaming ? UINT32_MAX : 36 + 2 * rate, 4);
        out.write("WAVEfmt ", 8);
        word(16, 4);
        word(1, 2);
        word(1, 2);
        word(rate, 4);
        word(2 * rate, 4);
        word(2, 2);
        word(16, 2);
        out.write("data", 4);
        word(streaming ? UINT32_MAX : 2 * rate, 4);
        for (size_t i = 0; i < rate; ++i) {
            word(8192, 2);
        }
    }

    /* a RIFF INFO chunk keeps this fixture independent of external encoders. */
    void addWaveTags(const fs::path& path, uint8_t rating) {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(0, std::ios::end);
        const auto writeWord = [&](uint32_t value) {
            for (unsigned i = 0; i < 4; ++i) {
                file.put(static_cast<char>(value >> (8 * i)));
            }
        };
        file.write("LIST", 4);
        writeWord(40);
        file.write("INFOINAM", 8);
        writeWord(12);
        file.write("Test title\0\0", 12);
        file.write("IART", 4);
        writeWord(8);
        file.write("Artist\0\0", 8);
        /* ID3 carries cover art and replay gain, which RIFF INFO cannot store. */
        std::string frames;
        const auto frame = [&](const char* id, const std::string& data) {
            frames.append(id, 4);
            const auto size = static_cast<uint32_t>(data.size());
            for (int shift = 24; shift >= 0; shift -= 8) {
                frames.push_back(static_cast<char>(size >> shift));
            }
            frames.append(2, '\0');
            frames += data;
        };
        std::string gain(1, '\0');
        gain += "REPLAYGAIN_TRACK_GAIN";
        gain.push_back('\0');
        gain += "+1.0 dB";
        frame("TXXX", gain);
        std::string popularimeter = "listener@example.com";
        popularimeter.push_back('\0');
        popularimeter.push_back(static_cast<char>(rating));
        popularimeter.append(4, '\0');
        frame("POPM", popularimeter);
        frame("TCON", std::string(1, '\0') + "Drone;  Ambient;;");
        std::string picture(1, '\0');
        picture.append("image/png", 9);
        picture.push_back('\0');
        picture.push_back(3);
        picture.push_back('\0');
        picture.append(40, 'a');
        frame("APIC", picture);
        std::string id3("ID3\x03\0\0", 6);
        const auto size = static_cast<uint32_t>(frames.size());
        for (int shift = 21; shift >= 0; shift -= 7) {
            id3.push_back(static_cast<char>((size >> shift) & 0x7f));
        }
        id3 += frames;
        file.write("ID3 ", 4);
        writeWord(static_cast<uint32_t>(id3.size()));
        file.write(id3.data(), id3.size());
        if (id3.size() % 2) {
            file.put('\0');
        }
        const auto end = file.tellp();
        file.seekp(4);
        writeWord(static_cast<uint32_t>(end) - 8);
    }

    /* a FLAC stream header and a Vorbis comment exercise the reader without an encoder. */
    void writeFlacTags(const fs::path& path) {
        std::ofstream file(path, std::ios::binary);
        file.write("fLaC\x00\x00\x00\x22", 8);
        file.write("\x10\x00\x10\x00\x00\x00\x00\x00\x00\x00", 10);
        file.write("\x0a\xc4\x40\xf0\x00\x00\xac\x44", 8);
        file << std::string(16, '\0');

        constexpr std::string_view lyrics = "LYRICS=first line\nsecond line";
        file.write("\x84\x00\x00", 3);
        file.put(static_cast<char>(12 + lyrics.size()));
        file.write("\x00\x00\x00\x00\x01\x00\x00\x00", 8);
        file.put(static_cast<char>(lyrics.size()));
        file.write("\x00\x00\x00", 3);
        file << lyrics;
    }

    /* put video first, as in a typical movie. the tag reader only needs
    the track headers and sample description, so no encoder is required. */
    void writeMp4(const fs::path& path, bool withAudio) {
        const auto word = [](uint32_t value) {
            std::string bytes;
            for (int shift = 24; shift >= 0; shift -= 8) {
                bytes.push_back(static_cast<char>(value >> shift));
            }
            return bytes;
        };
        const auto atom = [&](const char* type, const std::string& data) {
            return word(static_cast<uint32_t>(data.size() + 8)) + type + data;
        };
        const auto handler = [&](const char* type) {
            return atom("hdlr", std::string(8, '\0') + type + std::string(12, '\0'));
        };
        auto tracks = atom("trak", atom("mdia", handler("vide")));
        if (withAudio) {
            /* two seconds of stereo AAC. sample entries store the rate as 16.16 fixed point. */
            constexpr uint32_t rate = 44100;
            const auto header = atom("mdhd", std::string(12, '\0') + word(rate) + word(2 * rate) + word(0));
            const auto sample = atom("mp4a", std::string(16, '\0') + word((2 << 16) | 16) + word(0) + word(rate << 16));
            const auto description = atom("stsd", word(0) + word(1) + sample);
            const auto info = atom("minf", atom("stbl", description));
            tracks += atom("trak", atom("mdia", header + handler("soun") + info));
        }
        std::ofstream(path, std::ios::binary) << atom("ftyp", "isom" + word(0) + "isom") << atom("moov", tracks);
    }

    /* observe the actual destination granted to FFmpeg by host scratch. the
    fixture decodes on one worker, keeping the real host context unchanged. */
    struct ScratchWrites {
        size_t calls = 0;
        float* samples = nullptr;
    };
    thread_local ScratchWrites writes;

    mc_result MC_CALL observeWrite(void* context, mc_audio_scratch_buffer* buffer, mc_audio_buffer_view* view) {
        const auto status = scratch::Host().begin_write(context, buffer, view);
        if (status == MC_OK) {
            ++writes.calls;
            writes.samples = view->data;
        }
        return status;
    }

    /* decoding at a different device rate must preserve the last samples
    delayed inside libswresample, including when EOF and a partial block coincide. */
    void checkResampler(
        const mc_decoder_factory& factory, mc_plugin_services services, const std::string& path, bool wma)
    {
        auto observed = scratch::Host();
        observed.begin_write = observeWrite;
        services.audio_scratch = &observed;
        mc_stream input = MC_STREAM_DEFAULT;
        check(musik::core::io::CreateLocalFileSource(input) == MC_OK, "create file source");
        check(input.api->open(input.instance, path.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open resampler input");
        void* decoder = nullptr;
        const auto& api = *factory.instance_api;
        check(factory.create(factory.context, &services, &decoder, nullptr) == MC_OK, "create FFmpeg decoder");
        check(api.open(decoder, &input, nullptr) == MC_OK && api.set_preferred_sample_rate(decoder, 48000) == MC_OK,
            "select output rate");

        const mc_audio_format format {
            .sample_rate = 48000,
            .channels = wma ? 2u : 1u,
            .channel_layout = 0,
        };
        mc_audio_scratch_buffer* buffer = nullptr;
        check(scratch::Host().create(nullptr, &format, 0, &buffer, nullptr) == MC_OK, "create scratch");
        /* WMA may supply a channel count without a layout. allow up to 100 ms
        of codec delay in the one-second tone, but require audio on both channels. */
        const auto tolerance = wma ? format.sample_rate / 10 : 0;
        size_t total = 0;
        double energy[2] {};
        mc_decode_state state = MC_DECODE_MORE;
        while (state != MC_DECODE_END) {
            writes = {};
            check(api.decode(decoder, buffer, &state, nullptr) == MC_OK, "resample PCM");
            mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
            check(scratch::Read(buffer, &pcm) == MC_OK && pcm.format.sample_rate == format.sample_rate &&
                    pcm.format.channels == format.channels,
                "preferred rate and channel count");
            check(pcm.frame_count || state == MC_DECODE_END, "decode makes progress");
            if (pcm.frame_count) {
                check(writes.calls == 1 && writes.samples == pcm.data, "one host write directly into published PCM");
            }
            for (size_t i = 0; i < pcm.frame_count; ++i) {
                if (wma) {
                    const auto* frame = pcm.data + i * format.channels;
                    energy[0] += frame[0] * frame[0];
                    energy[1] += frame[1] * frame[1];
                }
                else {
                    check(std::abs(pcm.data[i] - 0.25f) < 0.001f, "resampled amplitude");
                }
            }
            total += pcm.frame_count;
            check(total <= format.sample_rate + tolerance, "bounded output duration");
        }
        check(total >= format.sample_rate - tolerance, "drain delayed frames");
        if (wma) {
            for (double channel : energy) {
                check(std::isfinite(channel) && channel > 1, "decode stereo WMA audio");
            }
        }
        scratch::Host().destroy(nullptr, &buffer);
        api.destroy(decoder);
        input.api->destroy(input.instance);
    }

    /* this provider reports EOF with the last bytes. a second read before
    seeking is a contract failure. hide its length so the WAV demuxer has to
    discover EOF by reading instead of deriving it from the file size. */
    struct TerminalInput {
        const mc_stream_vtable* file;
        uint64_t length;
        bool ended = false;
        bool invalidState = false;
        unsigned endings = 0;
    };
    thread_local TerminalInput probe {};

    /* a distinct tone per half second reveals where playback actually resumes,
    even if the demuxer reports success at the requested time. */
    void writeLiveAudio(const mc_encoder_factory& factory, const mc_plugin_services& services, const fs::path& path) {
        mc_encoder encoder = MC_ENCODER_DEFAULT;
        const auto extension = path.extension().string();
        check(factory.create(factory.context, &services, extension.c_str(), &encoder, nullptr) == MC_OK,
            "create streaming encoder");
        const auto& api = *encoder.api;
        constexpr unsigned rate = 44100;
        check(api.streaming && api.initialize(encoder.instance, nullptr, rate, 2, 128) == MC_OK, "start live audio");
        std::ofstream file(path, std::ios::binary);
        std::vector<float> samples(rate);
        const mc_pcm_view pcm {
            .data = samples.data(),
            .frame_count = rate / 2,
            .format = {
                .sample_rate = rate,
                .channels = 2,
                .channel_layout = 0,
            },
        };
        mc_encoded_block block = MC_ENCODED_BLOCK_DEFAULT;
        for (int section = 0; section < 32; ++section) {
            const double step = 2 * std::numbers::pi * (section + 1) * 100 / rate;
            for (size_t i = 0; i < rate / 2; ++i) {
                samples[2 * i] = samples[2 * i + 1] = static_cast<float>(0.5 * std::sin(step * i));
            }
            check(api.encode(encoder.instance, &pcm, &block) == MC_OK, "encode tone");
            if (block.length) {
                file.write(block.data, block.length);
            }
        }
        check(api.flush(encoder.instance, &block) == MC_OK, "drain encoder");
        if (block.length) {
            file.write(block.data, block.length);
        }
        file.close();
        check(!file.fail(), "write live bytes without finalizing the header");
        api.destroy(encoder.instance);
    }

    void checkTranscodeSeek(const mc_decoder_vtable& api, void* decoder, bool live) {
        mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
        check(api.get_format(decoder, &format) == MC_OK, "get decoded format");
        mc_audio_scratch_buffer* buffer = nullptr;
        check(scratch::Host().create(nullptr, &format, 0, &buffer, nullptr) == MC_OK, "allocate seek scratch");
        /* skip codec startup delay, then count rising crossings over 100 ms. */
        const auto readTone = [&] {
            const size_t window = format.sample_rate / 10;
            size_t frames = 0;
            int crossings = 0;
            float previous = 0;
            while (frames < window * 2) {
                mc_decode_state state = MC_DECODE_MORE;
                check(api.decode(decoder, buffer, &state, nullptr) == MC_OK, "decode tone");
                mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
                check(scratch::Read(buffer, &pcm) == MC_OK && pcm.frame_count, "read decoded tone");
                for (size_t i = 0; i < pcm.frame_count && frames < window * 2; ++i, ++frames) {
                    const float sample = pcm.data[i * pcm.format.channels];
                    if (frames >= window && previous <= 0 && sample > 0) {
                        ++crossings;
                    }
                    previous = sample;
                }
            }
            return crossings;
        };
        check(std::abs(readTone() - 10) <= 2, "stream starts at zero");
        for (double target : { 9.6, 2.6, 0.0, 15.6, 3.6 }) {
            double actual = -1;
            check(api.seek(decoder, target, &actual, nullptr) == MC_OK, "seek transcoded audio");
            const int crossings = readTone();
            const int expected = (static_cast<int>(2 * target) + 1) * 10;
            if (std::abs(crossings - expected) > 2) {
                std::fprintf(
                    stderr, "seek to %.2fs expected %d Hz, decoded %d Hz\n", target, expected * 10, crossings * 10);
                check(false, "decoded audio matches the seek position");
            }
            if (live && target == 9.6) {
                check(!probe.endings, "forward seek does not need the end of the download");
            }
        }
        scratch::Host().destroy(nullptr, &buffer);
    }

    /* play the final PCM twice to verify that seeking resets the terminal latch. */
    void checkWaveSeekAfterEnd(const mc_decoder_vtable& api, void* decoder) {
        const mc_audio_format format {
            .sample_rate = 32000,
            .channels = 1,
            .channel_layout = 0,
        };
        mc_audio_scratch_buffer* buffer = nullptr;
        check(scratch::Host().create(nullptr, &format, 0, &buffer, nullptr) == MC_OK, "allocate");

        for (unsigned pass = 0; pass < 2; ++pass) {
            size_t frames = 0;
            mc_decode_state state = MC_DECODE_MORE;
            while (state != MC_DECODE_END) {
                check(api.decode(decoder, buffer, &state, nullptr) == MC_OK, "decode through terminal bytes");
                mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
                check(scratch::Read(buffer, &pcm) == MC_OK, "read decoded samples");
                frames += pcm.frame_count;
                check(frames <= 32000, "bounded track");
            }
            check(frames == 32000 && probe.endings > pass, "all terminal samples consumed");
            if (pass == 0) {
                double actual = -1;
                check(api.seek(decoder, 0, &actual, nullptr) == MC_OK && actual == 0, "seek after EOF");
            }
        }
        scratch::Host().destroy(nullptr, &buffer);
    }

    /* codecs must consume the bytes accompanying EOF and validate the read state. */
    void checkReadStates(
        const mc_decoder_factory& factory,
        const mc_plugin_services& services,
        const std::string& path,
        std::string_view family)
    {
        mc_stream file = MC_STREAM_DEFAULT;
        check(musik::core::io::CreateLocalFileSource(file) == MC_OK, "create input");
        check(file.api->open(file.instance, path.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open input");
        auto methods = *file.api;
        probe = {
            .file = file.api,
            .length = fs::file_size(musik::core::sdk::fs::pathFromUtf8(path)),
        };
        methods.get_info = [](void* instance, mc_stream_info* info) {
            const auto status = probe.file->get_info(instance, info);
            info->flags &= ~MC_STREAM_LENGTH_KNOWN;
            info->length_bytes = 0;
            return status;
        };
        methods.seek = [](void* instance, uint64_t offset, mc_error** error) {
            const auto status = probe.file->seek(instance, offset, error);
            if (status == MC_OK) {
                probe.ended = false;
            }
            return status;
        };
        methods.read = [](void* instance, void* dst, size_t size, size_t* count, mc_read_state* state,
                           mc_error** error) -> mc_result {
            check(!probe.ended, "decoder asked for more bytes after provider's terminal read");
            const auto status = probe.file->read(instance, dst, size, count, state, error);
            uint64_t position = 0;
            check(probe.file->tell(instance, &position) == MC_OK, "read position");
            if (probe.invalidState && *count) {
                *state = static_cast<mc_read_state>(UINT32_MAX);
            }
            else if (position == probe.length && *count) {
                *state = MC_READ_END;
                probe.ended = true;
                ++probe.endings;
            }
            return status;
        };
        file.api = &methods;
        const auto& api = *factory.instance_api;
        void* decoder = nullptr;
        check(factory.create(factory.context, &services, &decoder, nullptr) == MC_OK, "create decoder");
        check(api.open(decoder, &file, nullptr) == MC_OK, "open lengthless audio");
        const bool streaming = family.starts_with("streaming.");
        if (streaming) {
            checkTranscodeSeek(api, decoder, true);
        }
        else if (family == "ffmpeg") {
            checkWaveSeekAfterEnd(api, decoder);
        }
        else {
            check(probe.endings > 0, "module consumed its final input bytes");
        }
        api.destroy(decoder);

        if (streaming) {
            /* reopening the same bytes from the HTTP cache exposes the full length. */
            file.api = probe.file;
            check(file.api->seek(file.instance, 0, nullptr) == MC_OK, "rewind cached file");
            decoder = nullptr;
            check(factory.create(factory.context, &services, &decoder, nullptr) == MC_OK, "create cached decoder");
            check(api.open(decoder, &file, nullptr) == MC_OK, "open cached audio");
            checkTranscodeSeek(api, decoder, false);
            api.destroy(decoder);
            file.api = &methods;
        }

        /* a provider must use a documented read state even when it returned bytes. */
        check(methods.seek(file.instance, 0, nullptr) == MC_OK, "rewind");
        probe.invalidState = true;
        decoder = nullptr;
        check(factory.create(factory.context, &services, &decoder, nullptr) == MC_OK, "fresh decoder");
        check(api.open(decoder, &file, nullptr) == MC_ERROR_PLUGIN, "unknown read state rejected");
        api.destroy(decoder);
        file.api->destroy(file.instance);
    }

    /* a stream claims only complete, nonrecursive selectors. a numeric HTTP
    host is a valid container even though it resembles a nested track number. */
    void checkSelectors(PluginRegistry& registry, const char* plugin, bool gme) {
        const std::string prefix = gme ? "gme://" : "libopenmpt://";
        const std::string file = gme ? "track.nsf" : "track.mod";
        const auto source = registry.Find<mc_stream_factory>(plugin);
        check(source.Invoke([&](const auto& factory) {
            const auto claims = [&](const std::string& suffix) {
                const auto uri = prefix + suffix;
                mc_media_hint hint = MC_MEDIA_HINT_DEFAULT;
                hint.uri = { uri.data(), uri.size() };
                uint32_t supported = 0;
                check(factory.can_handle(factory.context, &hint, &supported) == MC_OK, "probe selector");
                return supported != 0;
            };
            check(claims("0/http://123/" + file), "numeric HTTP host");
            check(!claims("1xyz/" + file) && !claims("-1/" + file), "invalid subtrack number");
            check(!claims("0/") && !claims("0/another-format://1/" + file), "missing or nested container");
            return MC_OK;
        }) == MC_OK, "registered subtrack source");
    }

    void run(PluginRegistry& registry, const mc_plugin_services& services, const char* plugin, const std::string& uri,
        bool gme, bool validTrack) {
        const mc_string_view uriView { uri.data(), uri.size() };
        const auto providers = registry.ListCapabilities<mc_stream_factory, mc_decoder_factory, mc_dsp_factory>();
        check(providers.size() == 1 && providers.front().id == plugin, "one row for a multi-family provider");
        const auto& [source, codec, dsp] = providers.front().capabilities;
        check(source && codec && !dsp, "stream and decoder belong to the same provider");

        mc_stream stream = MC_STREAM_DEFAULT;
        check(source.Invoke([&](const auto& factory) {
            mc_media_hint hint = MC_MEDIA_HINT_DEFAULT;
            hint.uri = uriView;
            uint32_t supported = 0;
            check(factory.can_handle(factory.context, &hint, &supported) == MC_OK && supported, "virtual URI selected");
            stream.api = factory.instance_api;
            return factory.create(factory.context, &services, &stream.instance, nullptr);
        }) == MC_OK,
            "create source");
        check(stream.api->open(stream.instance, uri.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK, "open container");
        mc_stream_info info = MC_STREAM_INFO_DEFAULT;
        check(stream.api->get_info(stream.instance, &info) == MC_OK &&
                std::string_view(info.uri.data, info.uri.length) == uri,
            "decoder receives subsong URI");

        mc_decoder decoder = MC_DECODER_DEFAULT;
        check(codec.Invoke([&](const auto& factory) {
            mc_media_hint hint = MC_MEDIA_HINT_DEFAULT;
            hint.extension = info.extension;
            uint32_t supported = 0;
            check(factory.can_handle(factory.context, &hint, &supported) == MC_OK && supported,
                "container type retained");
            decoder.api = factory.instance_api;
            return factory.create(factory.context, &services, &decoder.instance, nullptr);
        }) == MC_OK,
            "create codec");
        const auto opened = decoder.api->open(decoder.instance, &stream, nullptr);
        check(opened == (validTrack ? MC_OK : MC_ERROR_IO), "subsong selection checked against real file");

        if (validTrack) {
            const mc_audio_format format {
                .sample_rate = 48000,
                .channels = 2,
                .channel_layout = 0,
            };
            mc_audio_scratch_buffer* buffer = nullptr;
            check(services.audio_scratch->create(nullptr, &format, 0, &buffer, nullptr) == MC_OK, "create scratch");
            mc_decode_state state = MC_DECODE_MORE;
            check(decoder.api->decode(decoder.instance, buffer, &state, nullptr) == MC_OK, "decode");
            mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
            check(
                scratch::Read(buffer, &pcm) == MC_OK && pcm.format.channels == 2 && pcm.frame_count > 0, "stereo PCM");
            if (gme) {
                check(pcm.frame_count == 1024 && state == MC_DECODE_MORE, "full GME block");
                check(decoder.api->decode(decoder.instance, buffer, &state, nullptr) == MC_OK &&
                        scratch::Read(buffer, &pcm) == MC_OK && pcm.frame_count == 176 && state == MC_DECODE_END,
                    "GME tail");
            }
            services.audio_scratch->destroy(nullptr, &buffer);
        }
        decoder.api->destroy(decoder.instance);
        stream.api->destroy(stream.instance);
    }
}

/* exercise the shipped provider through both registered factories. the test
injects only the host's source creator and settings, as an embedded host can. */
int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--provider-order") {
        const auto directory = musik::core::sdk::fs::pathFromUtf8(argv[0]).parent_path() / "plugins";
        const auto gme = directory / musik::core::sdk::fs::pathFromUtf8(argv[2]);
        const auto openmpt = directory / musik::core::sdk::fs::pathFromUtf8(argv[3]);
        /* put OpenMPT first by filename, opposite both plugin ID order and staging order. */
        std::filesystem::rename(gme, directory / ("02-gme" + gme.extension().string()));
        std::filesystem::rename(openmpt, directory / ("01-openmpt" + openmpt.extension().string()));

        PluginRegistry registry(pluginTestDispatcher());
        check(registry.Initialize(musik::core::sdk::fs::pathToUtf8(directory)) == MC_OK, "start registry");
        const auto providers = registry.ListCapabilities<mc_stream_factory, mc_decoder_factory,
            mc_encoder_factory, mc_dsp_factory>();
        check(providers.size() == 2 && providers[0].id == "org.musikcube.decoder.openmpt" &&
            providers[1].id == "org.musikcube.decoder.gme", "one row per provider in filename discovery order");
        return 0;
    }
    check(argc == 3, "expected fixture directory and family");
    const std::string_view family = argv[2];
    const bool gme = family == "gme";
    const bool streaming = family.starts_with("streaming.");
    const bool wma = family.ends_with(".wma");
    const bool ffmpeg = family == "ffmpeg" || streaming || wma;
    const bool taglib = family == "taglib";
    const char* plugin = taglib ? "c77ea7a4-5d57-4f17-8521-aba8eeadeda7"
        : ffmpeg                ? "f993ec34-ab43-4c6a-9a0a-6462b4ae1a1c"
        : gme                   ? "org.musikcube.decoder.gme"
                                : "org.musikcube.decoder.openmpt";
    const auto filename = streaming || wma
        ? std::string(family)
        : ffmpeg || taglib ? "rate.wav" : gme ? "selection.nsf" : "selection.mod";
    auto file = musik::core::sdk::fs::pathFromUtf8(argv[1]) / filename;
    const auto utf8 = file.u8string();
    const std::string path(utf8.begin(), utf8.end());
    mc_plugin_media_service media = MC_PLUGIN_MEDIA_SERVICE_DEFAULT;
    media.create_stream = [](void*, const char*, mc_stream* stream, mc_error**) {
        return musik::core::io::CreateLocalFileSource(*stream);
    };
    mc_plugin_settings_service prefs = MC_PLUGIN_SETTINGS_SERVICE_DEFAULT;
    prefs.read_number = readNumber;
    prefs.read_boolean = [](void*, const char*, bool fallback, bool* result) -> mc_result {
        *result = fallback;
        return MC_OK;
    };
    mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
    services.audio_scratch = &scratch::Host();
    services.media = &media;
    services.settings = &prefs;
    PluginRegistry registry(pluginTestDispatcher());
    const auto plugins = (musik::core::sdk::fs::pathFromUtf8(argv[0]).parent_path() / "plugins").u8string();
    check(registry.Initialize(std::string(plugins.begin(), plugins.end())) == MC_OK, "start registry");
    if (taglib) {
        const auto settings = registry.Find<mc_configuration_api>(plugin);
        check(settings.Invoke([](const auto& schema) {
            check(schema.boolean_count == 1 && !schema.booleans[0].default_value &&
                std::string_view(schema.booleans[0].key) == "split_genres_on_semicolon",
                "publish the genre splitting option");
            return MC_OK;
        }) == MC_OK, "tag reader settings");
        /* exercise the shipped plugin with actual tags, not a fake reader. */
        writeWave(file);
        addWaveTags(file, 64);
        CapturedTags tags;
        mc_metadata_writer writer = MC_METADATA_WRITER_DEFAULT;
        writer.context = &tags;
        writer.set_value = captureTag;
        writer.contains = hasTag;
        writer.contains_artwork = [](void* context, uint32_t* present) -> mc_result {
            *present = !static_cast<CapturedTags*>(context)->artwork.empty();
            return MC_OK;
        };
        writer.set_artwork = [](void* context, mc_byte_view data) -> mc_result {
            static_cast<CapturedTags*>(context)->artwork.assign(data.data, data.data + data.length);
            return MC_OK;
        };
        writer.set_replay_gain = [](void* context, const mc_replay_gain_values* gain) -> mc_result {
            static_cast<CapturedTags*>(context)->gain = *gain;
            return MC_OK;
        };
        const auto factory = registry.Find<mc_tag_reader_factory>(plugin);
        const auto readTags = [&](const auto& api, const char* extension, const std::string& source) {
            uint32_t supported = 0;
            check(api.can_read(api.context, extension, &supported) == MC_OK && supported, "accept tagged file");
            void* instance = nullptr;
            check(api.create(api.context, &services, &instance, nullptr) == MC_OK, "create tag reader");
            const auto status = api.instance_api->read(instance, source.c_str(), &writer, nullptr);
            api.instance_api->destroy(instance);
            return status;
        };
        const auto readWave = [&](const auto& api) {
            return readTags(api, "wav", path);
        };
        check(factory.Invoke(readWave) == MC_OK, "read WAV tags");
        check(tags.values["rating"] == "2", "import a two-star ID3 rating");
        check(tags.genres == std::set<std::string> { "Drone;  Ambient;;" }, "preserve original genre by default");
        prefs.read_boolean = [](void*, const char* key, bool fallback, bool* value) -> mc_result {
            check(std::string_view(key) == "split_genres_on_semicolon" && !fallback, "genre setting");
            *value = true;
            return MC_OK;
        };
        tags = {};
        check(factory.Invoke(readWave) == MC_OK && tags.genres == std::set<std::string> { "Drone", "Ambient" },
            "index each nonempty genre");
        check(tags.values["title"] == "Test title" && tags.values["artist"] == "Artist", "preserve title and artist");
        check(std::string(tags.artwork.begin(), tags.artwork.end()) == std::string(40, 'a'), "preserve cover art");
        check(tags.gain.track_gain.present && tags.gain.track_gain.value == 1.0f &&
            !tags.gain.track_peak.present && !tags.gain.album_gain.present && !tags.gain.album_peak.present,
            "preserve an explicit unity replay gain and absent tags");

        for (const auto& [rating, stars] :
            std::map<uint8_t, std::string> { { 0, "0" }, { 1, "1" }, { 128, "3" }, { 196, "4" }, { 255, "5" } })
        {
            writeWave(file);
            addWaveTags(file, rating);
            tags = {};
            check(factory.Invoke(readWave) == MC_OK && tags.values["rating"] == stars, "read ID3 rating");
        }

        const auto flac = file.parent_path() / "lyrics.flac";
        writeFlacTags(flac);
        tags = {};
        const auto flacPath = flac.u8string();
        check(factory.Invoke([&](const auto& api) {
            return readTags(api, "flac", std::string(flacPath.begin(), flacPath.end()));
        }) == MC_OK &&
                tags.values["lyrics"] == "first line\nsecond line",
            "read embedded Vorbis lyrics");

        const auto movie = file.parent_path() / "movie.MP4";
        const auto readMovie = [&](const auto& api) {
            return readTags(api, ".MP4", musik::core::sdk::fs::pathToUtf8(movie));
        };
        writeMp4(movie, true);
        tags = {};
        check(factory.Invoke(readMovie) == MC_OK && tags.values["channels"] == "2",
            "read the audio track after the video track in an MP4");
        writeMp4(movie, false);
        tags = {};
        check(factory.Invoke(readMovie) != MC_OK && tags.values.empty(), "skip video-only MP4 files");

        /* a failed host write must make the whole read fail so indexing does
        not treat partially written tags as a successful result. */
        writer.set_value = [](void*, mc_string_view, mc_string_view) -> mc_result { return MC_ERROR_IO; };
        check(factory.Invoke(readWave) == MC_ERROR_IO, "report metadata write failure");
    }
    else if (ffmpeg) {
        if (streaming) {
            const auto encoder = registry.Find<mc_encoder_factory>("d4d13803-a285-4481-ad1e-106131e0d523");
            check(encoder.Invoke([&](const auto& api) {
                writeLiveAudio(api, services, file);
                return MC_OK;
            }) == MC_OK,
                "registered streaming encoder");
        }
        const auto factory = registry.Find<mc_decoder_factory>(plugin);
        check(factory.Invoke([&](const auto& api) {
            if (wma) {
                checkResampler(api, services, path, true);
                return MC_OK;
            }
            if (!streaming) {
                writeWave(file);
                checkResampler(api, services, path, false);
                writeWave(file, true);
            }
            checkReadStates(api, services, path, family);
            return MC_OK;
        }) == MC_OK,
            "registered FFmpeg decoder");
    }
    else {
        checkSelectors(registry, plugin, gme);
        const auto bytes = gme ? silentNsf() : silentMod();
        std::ofstream(file, std::ios::binary).write(bytes.data(), bytes.size());
        if (!gme) {
            const auto factory = registry.Find<mc_decoder_factory>(plugin);
            check(factory.Invoke([&](const auto& api) {
                checkReadStates(api, services, path, family);
                return MC_OK;
            }) == MC_OK, "OpenMPT stream read states");
        }
        run(registry, services, plugin, (gme ? "gme://1/" : "libopenmpt://0/") + path, gme, true);
        run(registry, services, plugin, (gme ? "gme://2/" : "libopenmpt://1/") + path, gme, false);
    }
    check(registry.Shutdown() == MC_OK, "unload");
}
