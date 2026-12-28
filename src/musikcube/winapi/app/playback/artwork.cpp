#include "artwork.h"
#include "shared/theme/theme.h"
#include <shlwapi.h>
#include <wincodec.h>
#include <charconv>
#include <fstream>

namespace api = musik::core::api;
namespace fs = std::filesystem;
namespace {
    constexpr size_t Limit = 32 * 1024 * 1024;
    fs::path CacheFile(std::string_view key) {
        uint64_t hash = 14695981039346656037ull;

        for (unsigned char byte : key) {
            hash ^= byte;
            hash *= 1099511628211ull;
        }

        auto custom = _wgetenv(L"MUSIKCUBE_GUI_CONFIG");
        auto appdata = _wgetenv(L"LOCALAPPDATA");
        auto base = custom && *custom ? fs::path(custom) : fs::path(appdata ? appdata : L".") / L"musikcube-wtl";

        return base / L"artwork" / (std::to_wstring(hash) + L".image");
    }

    void Evict(const fs::path& directory) {
        std::vector<std::pair<fs::file_time_type, fs::path>> files;
        uintmax_t size = 0;

        for (auto& file : fs::directory_iterator(directory)) {
            if (file.path().extension() != L".image" || !file.is_regular_file()) {
                continue;
            }

            size += file.file_size();
            files.emplace_back(file.last_write_time(), file.path());
        }

        std::sort(files.begin(), files.end());

        for (auto& file : files) {
            if (size <= 256ull * 1024 * 1024) {
                break;
            }

            auto n = fs::file_size(file.second);

            if (fs::remove(file.second)) {
                size -= n;
            }
        }
    }

    std::unique_ptr<CImage> DecodeBytes(const std::vector<uint8_t>& bytes) {
        if (bytes.empty() || bytes.size() > Limit) {
            return {};
        }

        CComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(bytes.data(), (UINT) bytes.size()));
        CComPtr<IWICImagingFactory> factory;
        CComPtr<IWICBitmapDecoder> decoder;
        CComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0, height = 0;

        if (!stream || FAILED(factory.CoCreateInstance(CLSID_WICImagingFactory)) ||
            FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || !width || !height ||
            width > 4096 || height > 4096)
        {
            return {};
        }

        CComPtr<IWICBitmapScaler> scaler;
        auto ratio = std::min(1., 144. / std::max(width, height));
        width = std::max(1u, (UINT) (width * ratio));
        height = std::max(1u, (UINT) (height * ratio));

        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame, width, height, WICBitmapInterpolationModeFant)))
        {
            return {};
        }

        CComPtr<IWICFormatConverter> format;

        if (FAILED(factory->CreateFormatConverter(&format)) ||
            FAILED(format->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                WICBitmapPaletteTypeCustom)))
        {
            return {};
        }

        auto image = std::make_unique<CImage>();

        if (!image->Create(width, -(int) height, 32, CImage::createAlphaChannel)) {
            return {};
        }

        if (FAILED(format->CopyPixels(nullptr, width * 4, width * height * 4, (BYTE*) image->GetBits()))) {
            return {};
        }

        return image;
    }
}

Artwork::~Artwork() {
    for (auto& job : jobs) {
        if (job.worker.joinable()) {
            job.worker.join();
        }
    }
}

void Artwork::Clear() {
    ++this->revision;
    this->image.reset();
    this->previous.reset();
    transition.Stop();
    fade = {};
    this->reveal = 0;
    this->collapseAfterFade = false;
}

void Artwork::Dismiss(HWND owner) {
    ++this->revision;
    this->SetImage(owner, {});
}

void Artwork::SetImage(HWND owner, Picture next) {
    if (this->imageChanged) {
        this->imageChanged(next.get());
    }
    if (!next) {
        this->FadeCover(owner);

        if (this->previous) {
            this->collapseAfterFade = true;
        }
        else if (this->reveal > 0 && (!transition.Running() || this->targetReveal != 0)) {
            this->StartTransition(owner, 0);
        }

        return;
    }

    this->collapseAfterFade = false;

    if (this->image) {
        this->previous = std::move(this->image);
        fade.previous = fade.progress;
    }
    else if (this->previous) {
        fade.previous = fade.Outgoing(false);
    }

    this->image = std::move(next);
    this->StartTransition(owner, 1);
}

void Artwork::FadeCover(HWND owner) {
    if (!this->image) {
        return;
    }

    this->collapseAfterFade = false;
    this->previous = std::move(this->image);
    fade.previous = fade.progress;

    // Keep the frame at its current width until the lookup confirms there is no cover.
    this->StartTransition(owner, this->reveal);
}

void Artwork::StartTransition(HWND owner, double target) {
    this->targetReveal = target;
    const double from = reveal;
    transition.Start(owner, 180, wtl::Easing::EaseOut, [this, owner, from, target](double progress) {
        fade.progress = progress;
        const double next = from + (target - from) * progress;
        if (next != reveal) {
            reveal = next;
            if (revealChanged) {
                revealChanged();
            }
        }
        InvalidateRect(owner, nullptr, FALSE);
        if (progress == 1) {
            previous.reset();
            if (collapseAfterFade) {
                collapseAfterFade = false;
                StartTransition(owner, 0);
            }
        }
    });
}

void Artwork::Decode(HWND owner, fs::path file, Bytes bytes, std::function<void()> miss) {
    // A packaged task makes its future ready before waking the UI.
    std::packaged_task<Picture()> task([file = std::move(file), bytes = std::move(bytes)]() mutable -> Picture {
        HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        struct Apartment {
            HRESULT init;
            ~Apartment() {
                if (SUCCEEDED(init)) {
                    CoUninitialize();
                }
            }
        } apartment { init };

        if (FAILED(init)) {
            return {};
        }

        bool cached = bytes.empty();

        try {
            if (cached) {
                std::ifstream input(file, std::ios::binary | std::ios::ate);
                auto size = input.tellg();

                if (size <= 0 || size > (std::streamoff) Limit) {
                    return {};
                }

                bytes.resize((size_t) size);
                input.seekg(0);

                if (!input.read((char*) bytes.data(), size)) {
                    return {};
                }
            }

            auto bitmap = DecodeBytes(bytes);

            if (!bitmap) {
                if (cached) {
                    fs::remove(file);
                }

                return {};
            }

            if (!cached) {
                std::error_code ec;
                fs::create_directories(file.parent_path(), ec);
                auto temporary = file;
                temporary += std::to_wstring(GetCurrentThreadId()) + L".tmp";
                std::ofstream out(temporary, std::ios::binary);
                out.write((char*) bytes.data(), bytes.size());
                out.close();

                if (out) {
                    MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
                }

                fs::remove(temporary, ec);

                try {
                    Evict(file.parent_path());
                }
                catch (const fs::filesystem_error&) {
                }
            }

            return bitmap;
        }
        catch (const fs::filesystem_error&) {
            return {};
        }
    });
    auto work = task.get_future();
    jobs.push_back({ {}, revision, std::move(work), std::move(miss) });
    jobs.back().worker = std::thread([owner, task = std::move(task)]() mutable {
        task();
        PostMessageW(owner, Ready, 0, 0);
    });
}

void Artwork::Complete(HWND owner) {
    for (size_t i = 0; i < jobs.size();) {
        if (jobs[i].work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++i;
            continue;
        }

        jobs[i].worker.join();
        Job job = std::move(jobs[i]);
        jobs.erase(jobs.begin() + i);

        if (job.revision != revision) {
            continue;
        }

        auto next = job.work.get();

        if (!next && job.miss) {
            job.miss();
        }
        else {
            this->SetImage(owner, std::move(next));
        }
    }
}

void Artwork::Read(api::Context& context, api::Playback& playback, HWND owner) {
    const auto version = ++this->revision;
    auto state = playback.State();

    if (!state ||
        (state->transport_state == MC_PLAYBACK_STOPPED && state->stream != MC_PLAYBACK_STREAM_BUFFERING &&
            state->stream != MC_PLAYBACK_STREAM_BUFFERED))
    {
        this->SetImage(owner, {});
        return;
    }

    auto track = playback.CurrentTrack();

    if (!track) {
        /* buffering can precede the new track identity. keep the last
        accepted cover until the lookup has a definite result. */
        if (state->stream != MC_PLAYBACK_STREAM_BUFFERING) {
            this->SetImage(owner, {});
        }
        return;
    }

    this->collapseAfterFade = false;

    if (transition.Running() && this->targetReveal == 0 && this->reveal > 0) {
        this->StartTransition(owner, this->reveal);
    }

    this->FadeCover(owner);
    auto library = std::make_shared<api::Library>(track->GetLibrary());
    const auto source = library->GetStatus().uuid;
    track->Read(context, { MC_TRACK_FIELD_THUMBNAIL_ID, MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_ALBUM_ARTIST },
        [this, &context, owner, version, library, source](mc_result result, api::TrackPage page, std::string_view) {
            if (version != this->revision) {
                return;
            }
            if (result != MC_OK || !page.Size()) {
                this->SetImage(owner, {});
                return;
            }

            auto row = page.Track(0);
            auto text = row.Value(MC_TRACK_FIELD_THUMBNAIL_ID);
            int64_t cover = 0;

            if (text.empty() || std::from_chars(text.data(), text.data() + text.size(), cover).ec != std::errc() ||
                cover <= 0)
            {
                this->SetImage(owner, {});
                return;
            }

            auto file = CacheFile(source + "\n" + std::to_string(cover) + "\n" + std::string(row.Album()) + "\n" +
                std::string(row.AlbumArtist()));
            Decode(GetAncestor(owner, GA_ROOTOWNER), file, {}, [this, &context, owner, library, version, file, cover] {
                struct Request {
                    Artwork& target;
                    HWND owner;
                    unsigned version;
                    fs::path file;
                };

                auto state = std::make_unique<Request>(Request { *this, owner, version, file });
                mc_request_id request = 0;
                auto r = mc_library_read_thumbnail_async(
                    context.Get(), library->Get(), cover,
                    [](mc_result r, mc_byte_view data, const mc_error*, void* user) {
                        std::unique_ptr<Request> state(static_cast<Request*>(user));

                        if (state->version != state->target.revision) {
                            return;
                        }

                        if (r != MC_OK || !data.length || data.length > Limit) {
                            state->target.SetImage(state->owner, {});
                            return;
                        }


                        state->target.Decode(GetAncestor(state->owner, GA_ROOTOWNER), state->file,
                            Bytes(data.data, data.data + data.length));
                    },
                    state.get(), &request);
                if (r == MC_OK) {
                    state.release();
                }
                else {
                    this->SetImage(owner, {});
                }
            });
        });
}

void Artwork::Draw(HDC dc, RECT rect) {
    SetDCBrushColor(dc, wtl::Theme::Current().background);
    FillRect(dc, &rect, (HBRUSH) GetStockObject(DC_BRUSH));

    // The child window clips the cover as its slot opens, without scaling the image.
    const int slotSize = rect.bottom - rect.top;
    const int size = slotSize - 2;
    auto draw = [&](const Picture& picture, BYTE opacity) {
        if (!picture || !opacity || size <= 0) {
            return;
        }

        const auto scale = (double) size / std::max(picture->GetWidth(), picture->GetHeight());
        const int width = (int) (picture->GetWidth() * scale);
        const int height = (int) (picture->GetHeight() * scale);
        picture->AlphaBlend(dc, rect.left + (slotSize - width) / 2, rect.top + (slotSize - height) / 2, width, height,
            0, 0, picture->GetWidth(), picture->GetHeight(), opacity);
    };

    fade.PaintLayers(previous, image, draw);
    SetDCBrushColor(dc, wtl::Theme::Current().border);
    FrameRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
