//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "TaglibMetadataReader.h"

#include <musikcore/common/String.h>

#include <taglib/tlist.h>
#include <taglib/tfile.h>
#include <taglib/tag.h>
#include <taglib/fileref.h>
#include <taglib/audioproperties.h>
#include <taglib/mpegfile.h>
#include <taglib/id3v1tag.h>
#include <taglib/id3v1genres.h>
#include <taglib/id3v2tag.h>
#include <taglib/id3v2header.h>
#include <taglib/id3v2frame.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/commentsframe.h>
#include <taglib/mp4file.h>
#include <taglib/oggfile.h>
#include <taglib/opusfile.h>
#include <taglib/flacfile.h>
#include <taglib/wavpackfile.h>
#include <taglib/xiphcomment.h>
#include <taglib/tpropertymap.h>
#include <taglib/aifffile.h>
#include <taglib/wavfile.h>
#include <taglib/textidentificationframe.h>

#include <vector>
#include <limits>
#include <string>
#include <set>
#include <iostream>
#include <functional>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <string.h>

using namespace musik::core::sdk;

static std::set<std::string> SUPPORTED_FORMATS = {
    "aac",
    "aif",
    "aiff",
    "alac",
    "ape",
    "flac",
    "m4a",
    "mp3",
    "mpc",
    "ogg",
    "opus",
    "wav",
    "wave",
    "wma",
    "wv",
};

static std::set<std::string> ID3V2_FORMATS = {
    "mp3",
    "aac"
};

#ifdef WIN32
static inline std::wstring utf8to16(const char* utf8) {
    int size = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, 0, 0);
    if (size <= 0) return L"";
    wchar_t* buffer = new wchar_t[size];
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buffer, size);
    std::wstring utf16fn(buffer);
    delete[] buffer;
    return utf16fn;
}
#endif

static TagLib::FileRef resolveOggType(const char* uri) {
    try {
#ifdef WIN32
        FILE* file = nullptr;
        _wfopen_s(&file, utf8to16(uri).c_str(), L"rb");
#else
        FILE* file = fopen(uri, "rb");
#endif
        if (file) {
            static const char OGG_OPUS_HEADER[8] = {'O','p','u','s','H','e','a','d'};

            char buffer[512];
            size_t read = fread(buffer, 1, sizeof(buffer), file);
            fclose(file);

            if (read == sizeof(buffer)) {
                auto it = std::search(
                    std::begin(buffer), std::end(buffer),
                    std::begin(OGG_OPUS_HEADER), std::end(OGG_OPUS_HEADER));

                if (it != std::end(buffer)) {
#ifdef WIN32
                    const std::wstring uri16 = utf8to16(uri);
                    return TagLib::FileRef(new TagLib::Ogg::Opus::File(uri16.c_str()));
#else
                    return TagLib::FileRef(new TagLib::Ogg::Opus::File(uri));
#endif
                }
            }

        }
    }
    catch (...) {
        /* ugh. yay. */
    }
    return TagLib::FileRef();
}

static bool isValidYear(const std::string& year) {
    try {
        return year.size() && std::stoi(year) > 0;
    }
    catch (...) {
    }
    return false;
}

static mc_replay_gain_value parseReplayGain(const std::string& input) {
    if (input.empty()) {
        return {};
    }
    try {
        size_t consumed = 0;
        const float value = std::stof(input, &consumed);
        const auto suffix = str::ToLowerCopy(str::Trim(input.substr(consumed)));
        if (std::isfinite(value) && (suffix.empty() || suffix == "db")) {
            return { value, true };
        }
    }
    catch (const std::invalid_argument&) {
    }
    catch (const std::out_of_range&) {
    }
    return {};
}

static bool hasReplayGain(const mc_replay_gain_values& gain) {
    return gain.album_gain.present || gain.album_peak.present || gain.track_gain.present || gain.track_peak.present;
}

static inline void processAlbumArt(TagLib::List<TagLib::FLAC::Picture*> pictures, MetadataWriter* target) {
    for (auto picture : pictures) {
        if (picture->type() == TagLib::FLAC::Picture::FrontCover) {
            auto byteVector = picture->data();
            if (byteVector.size()) {
                target->SetThumbnail(byteVector.data(), byteVector.size());
            }
            break;
        }
    }
}

TaglibMetadataReader::TaglibMetadataReader(bool splitGenres) : splitGenres(splitGenres) {
}

TaglibMetadataReader::~TaglibMetadataReader() {
}

bool TaglibMetadataReader::CanRead(const char *extension) {
    if (extension && strlen(extension)) {
        std::string withoutLeadingDot = std::string(extension[0] == '.' ? &extension[1] : extension);
        std::string ext = str::ToLowerCopy(withoutLeadingDot);
        return SUPPORTED_FORMATS.find(ext) != SUPPORTED_FORMATS.end();
    }
    return false;
}

bool TaglibMetadataReader::Read(const char* uri, MetadataWriter *track) {
    std::string path(uri);
    std::string extension;

    const std::string::size_type lastDot = path.find_last_of(".");
    if (lastDot != std::string::npos) {
        extension = path.substr(lastDot + 1).c_str();
    }

    /* first, process everything except ID3v2. this logic applies
    to everything except ID3v2 (including ID3v1) */
    try {
        this->ReadGeneric(uri, extension, track);
    }
    catch (...) {
        std::cerr << "generic tag read for " << uri << "failed!";
    }

    /* ID3v2 is a trainwreck, so it requires special processing */
    if (extension.size()) {
        if (ID3V2_FORMATS.find(str::ToLowerCopy(extension)) != ID3V2_FORMATS.end()) {
            this->ReadID3V2(uri, track);
        }
    }

    /* always use the filename as the title if we can't resolve one */
    if (!track->Contains("title")) {
        this->SetTagValue("title", uri, track);
    }

    return true;
}

bool TaglibMetadataReader::ReadGeneric(
    const char* uri, const std::string& extension, MetadataWriter *target)
{
#ifdef WIN32
    TagLib::FileRef file(utf8to16(uri).c_str());
#else
    TagLib::FileRef file(uri);
#endif

    /* ogg is a container format, but taglib sees the extension and
    assumes it's a vorbis file. in this case, we'll read the header
    and try to guess the filetype */
    if (file.isNull() && extension == "ogg") {
        file = TagLib::FileRef(); /* closes the file */
        file = resolveOggType(uri);
    }

    TagLib::Tag *tag = file.tag();
    if (tag) {
        this->ReadBasicData(file.tag(), uri, target);

        /* wav files can have metadata in the RIFF header, or, in some cases,
        with an embedded id3v2 tag */
        auto wavFile = dynamic_cast<TagLib::RIFF::WAV::File*>(file.file());
        if (wavFile) {
            if (wavFile->hasInfoTag()) {
                this->ReadBasicData(wavFile->InfoTag(), uri, target);
            }
            if (wavFile->hasID3v2Tag()) {
                this->ReadID3V2(wavFile->ID3v2Tag(), target);
            }
        }

        /* aif files are similar to wav files, but for some reason taglib
        doesn't seem to expose non-id3v2 tags */
        const auto aifFile = dynamic_cast<TagLib::RIFF::AIFF::File*>(file.file());
        if (aifFile) {
            if (aifFile->hasID3v2Tag()) {
                this->ReadID3V2(aifFile->tag(), target);
            }
        }

        /* taglib hides certain properties (like album artist) in the XiphComment's
        field list. if we're dealing with a straight-up Xiph tag, process it now */
        const auto xiphTag = dynamic_cast<TagLib::Ogg::XiphComment*>(tag);
        if (xiphTag) {
            processAlbumArt(xiphTag->pictureList(), target);
            this->ReadFromMap(xiphTag->fieldListMap(), target);
            this->ExtractReplayGain(xiphTag->fieldListMap(), target);
        }

        /* if this isn't a xiph tag, the file format may have some other custom
        properties. let's see if we can pull them out here... */
        if (!xiphTag) {
            bool handled = false;

            /* flac files may have more than one type of tag embedded. see if there's
            see if there's a xiph comment buried deep. */
            auto flacFile = dynamic_cast<TagLib::FLAC::File*>(file.file());
            if (flacFile) {
                processAlbumArt(flacFile->pictureList(), target);
                if (flacFile->hasXiphComment()) {
                    this->ReadFromMap(flacFile->xiphComment()->fieldListMap(), target);
                    this->ExtractReplayGain(flacFile->xiphComment()->fieldListMap(), target);
                    handled = true;
                }
            }

            /* similarly, mp4 buries disc number and album artist. however, taglib does
            NOT exposed a map with normalized keys, so we have to do special property
            handling here... */
            if (!handled) {
                const auto mp4File = dynamic_cast<TagLib::MP4::File*>(file.file());
                if (mp4File && mp4File->hasMP4Tag()) {
                    auto mp4TagMap = static_cast<TagLib::MP4::Tag*>(tag)->itemMap();
                    this->ExtractValueForKey(mp4TagMap, "aART", "album_artist", target);
                    this->ExtractValueForKey(mp4TagMap, "disk", "disc", target);
                    this->ExtractReplayGain(mp4TagMap, target);
                    handled = true;
                }
            }

            if (!handled) {
                const auto wvFile = dynamic_cast<TagLib::WavPack::File*>(file.file());
                if (wvFile && wvFile->hasAPETag()) {
                    this->ReadFromMap(wvFile->properties(), target);
                    this->ExtractReplayGain(wvFile->properties(), target);
                    handled = true;
                }
            }
        }

        TagLib::AudioProperties *audio = file.audioProperties();
        this->SetAudioProperties(audio, target);
    }

    return true;
}

void TaglibMetadataReader::ExtractValueForKey(
    const TagLib::MP4::ItemMap& map,
    const std::string& inputKey,
    const std::string& outputKey,
    MetadataWriter *target)
{
    if (map.contains(inputKey.c_str())) {
        TagLib::StringList value = map[inputKey.c_str()].toStringList();
        if (value.size()) {
            this->SetTagValue(outputKey.c_str(), value[0], target);
        }
    }
}

std::string TaglibMetadataReader::ExtractValueForKey(
    const TagLib::MP4::ItemMap& map,
    const std::string& inputKey,
    const std::string& defaultValue)
{
    if (map.contains(inputKey.c_str())) {
        TagLib::StringList value = map[inputKey.c_str()].toStringList();
        if (value.size()) {
            return value[0].to8Bit(true);
        }
    }
    return defaultValue;
}

template <typename T>
void TaglibMetadataReader::ExtractValueForKey(
    const T& map,
    const std::string& inputKey,
    const std::string& outputKey,
    MetadataWriter *target)
{
    if (map.contains(inputKey.c_str())) {
        TagLib::StringList value = map[inputKey.c_str()];
        if (value.size()) {
            this->SetTagValue(outputKey.c_str(), value[0], target);
        }
    }
}

template <typename T>
void TaglibMetadataReader::ReadFromMap(const T& map, MetadataWriter *target) {
    ExtractValueForKey(map, "DISCNUMBER", "disc", target);
    ExtractValueForKey(map, "ALBUM ARTIST", "album_artist", target);
    ExtractValueForKey(map, "ALBUMARTIST", "album_artist", target);
    ExtractValueForKey(map, "RATING", "rating", target);
}

void TaglibMetadataReader::WriteSplitGenres(
    const TagLib::PropertyMap& properties, const TagLib::String& fallback, MetadataWriter* target)
{
    /* keep native multi-value fields separate before interpreting literal semicolons. */
    const auto genres = properties.contains("GENRE") ? properties["GENRE"] : TagLib::StringList(fallback);
    for (const auto& genre : genres) {
        for (const auto& part : genre.split(";")) {
            this->SetTagValue("genre", part.stripWhiteSpace(), target);
        }
    }
}

template<typename T>
void TaglibMetadataReader::ReadBasicData(const T* tag, const char* uri, MetadataWriter *target) {
    if (tag) {
        this->SetTagValue("title", tag->title(), target);
        this->SetTagValue("album", tag->album(), target);
        this->SetTagValue("artist", tag->artist(), target);
        const auto properties = tag->properties();
        if (this->splitGenres) {
            this->WriteSplitGenres(properties, tag->genre(), target);
        }
        else {
            this->SetTagValue("genre", tag->genre(), target);
        }
        this->SetTagValue("comment", tag->comment(), target);

        if (tag->track()) {
            this->SetTagValue("track", tag->track(), target);
        }

        if (tag->year()) {
            this->SetTagValue("year", tag->year(), target);
        }

        /* read some generic key/value pairs that don't have direct accessors */
        this->ReadFromMap(properties, target);
    }
}

template <typename T>
std::string TaglibMetadataReader::ExtractValueForKey(
    const T& map,
    const std::string& inputKey,
    const std::string& defaultValue)
{
    if (map.contains(inputKey.c_str())) {
        TagLib::StringList value = map[inputKey.c_str()];
        if (value.size()) {
            return value[0].to8Bit(true);
        }
    }
    return defaultValue;
}

template <typename T>
void TaglibMetadataReader::ExtractReplayGain(const T& map, MetadataWriter *target)
{
    try {
        mc_replay_gain_values replayGain = MC_REPLAY_GAIN_VALUES_DEFAULT;

        replayGain.track_gain = parseReplayGain(ExtractValueForKey(map, "REPLAYGAIN_TRACK_GAIN", ""));
        replayGain.track_peak = parseReplayGain(ExtractValueForKey(map, "REPLAYGAIN_TRACK_PEAK", ""));
        replayGain.album_gain = parseReplayGain(ExtractValueForKey(map, "REPLAYGAIN_ALBUM_GAIN", ""));
        replayGain.album_peak = parseReplayGain(ExtractValueForKey(map, "REPLAYGAIN_ALBUM_PEAK", ""));

        if (hasReplayGain(replayGain)) {
            target->SetReplayGain(replayGain);
        }
    }
    catch (...) {
        /* let's not allow weird replay gain tags to crash indexing... */
    }
}

void TaglibMetadataReader::SetTagValueWithPossibleTotal(
    const std::string& value, const std::string& valueKey, const std::string& totalKey, MetadataWriter* track)
{
    std::vector<std::string> parts = str::Split(value, "/");
    this->SetTagValue(valueKey.c_str(), parts[0].c_str(), track);
    if (parts.size() > 1) {
        this->SetTagValue(totalKey.c_str(), parts[1].c_str(), track);
    }
}

bool TaglibMetadataReader::ReadID3V2(const char* uri, MetadataWriter *track) {
    TagLib::ID3v2::FrameFactory::instance()->setDefaultTextEncoding(TagLib::String::UTF8);

#ifdef WIN32
    TagLib::MPEG::File file(utf8to16(uri).c_str());
#else
    TagLib::MPEG::File file(uri);
#endif

    /* audio properties include things like bitrate, channels, and duration */
    TagLib::AudioProperties *audio = file.audioProperties();
    if (audio) {
        this->SetAudioProperties(audio, track);
    }

    auto id3v2 = file.ID3v2Tag();
    if (id3v2) {
        return this->ReadID3V2(id3v2, track);
    }

    return false;
}

bool TaglibMetadataReader::ReadID3V2(TagLib::ID3v2::Tag *id3v2, MetadataWriter *track) {
    try {
        if (id3v2) {
            TagLib::ID3v2::FrameListMap allTags = id3v2->frameListMap();

            if (!id3v2->title().isEmpty()) {
                this->SetTagValue("title", id3v2->title(), track);
            }

            this->SetTagValue("album", id3v2->album(), track);

            /* year */

            if (!track->Contains("year") && !allTags["TYER"].isEmpty()) { /* ID3v2.3*/
                auto year = allTags["TYER"].front()->toString().substr(0, 4);
                if (isValidYear(year.to8Bit(true))) {
                    this->SetTagValue("year", year, track);
                }
            }

            if (!track->Contains("year") && !allTags["TDRC"].isEmpty()) { /* ID3v2.4*/
                auto year = allTags["TDRC"].front()->toString().substr(0, 4);
                if (isValidYear(year.to8Bit(true))) {
                    this->SetTagValue("year", year, track);
                }
            }

            if (!track->Contains("year") && !allTags["TCOP"].isEmpty()) { /* ID3v2.3*/
                auto year = allTags["TCOP"].front()->toString().substr(0, 4);
                if (isValidYear(year.to8Bit(true))) {
                    this->SetTagValue("year", year, track);
                }
            }

            /* replay gain */

            auto txxx = allTags["TXXX"];
            if (!txxx.isEmpty()) {
                mc_replay_gain_values replayGain = MC_REPLAY_GAIN_VALUES_DEFAULT;


                for (auto current : txxx) {
                    using UTIF = TagLib::ID3v2::UserTextIdentificationFrame;
                    const UTIF* utif = dynamic_cast<UTIF*>(current);
                    if (utif) {
                        auto name = utif->description().upper();
                        auto values = utif->fieldList();
                        if (values.size() > 0) {
                            if (name == "REPLAYGAIN_TRACK_GAIN") {
                                replayGain.track_gain = parseReplayGain(utif->fieldList().back().to8Bit(true));
                            }
                            else if (name == "REPLAYGAIN_TRACK_PEAK") {
                                replayGain.track_peak = parseReplayGain(utif->fieldList().back().to8Bit(true));
                            }
                            else if (name == "REPLAYGAIN_ALBUM_GAIN") {
                                replayGain.album_gain = parseReplayGain(utif->fieldList().back().to8Bit(true));
                            }
                            else if (name == "REPLAYGAIN_ALBUM_PEAK") {
                                replayGain.album_peak = parseReplayGain(utif->fieldList().back().to8Bit(true));
                            }
                        }
                    }
                }

                if (hasReplayGain(replayGain)) {
                    track->SetReplayGain(replayGain);
                }
            }

            /* TRCK is the track number (or "trackNum/totalTracks") */
            if (!allTags["TRCK"].isEmpty()) {
                std::string trackNumber = allTags["TRCK"].front()->toString().to8Bit(true);
                this->SetTagValueWithPossibleTotal(trackNumber, "track", "totaltracks", track);
            }

            /* TPOS is the disc number (or "discNum/totalDiscs") */
            if (!allTags["TPOS"].isEmpty()) {
                std::string discNumber = allTags["TPOS"].front()->toString().to8Bit(true);
                this->SetTagValueWithPossibleTotal(discNumber, "disc", "totaldiscs", track);
            }
            else {
                this->SetTagValue("disc", "1", track);
                this->SetTagValue("totaldiscs", "1", track);
            }

            const int rating = this->ExtractRatingFromPopularimeter(allTags["POPM"]);
            this->SetTagValue("rating", rating, track);

            this->SetTagValues("bpm", allTags["TBPM"], track);
            this->SetSlashSeparatedValues("composer", allTags["TCOM"], track);
            this->SetTagValues("copyright", allTags["TCOP"], track);
            this->SetTagValues("encoder", allTags["TENC"], track);
            this->SetTagValues("writer", allTags["TEXT"], track);
            this->SetTagValues("org.writer", allTags["TOLY"], track);
            this->SetSlashSeparatedValues("publisher", allTags["TPUB"], track);
            this->SetTagValues("mood", allTags["TMOO"], track);
            this->SetTagValues("org.artist", allTags["TOPE"], track);
            this->SetTagValues("language", allTags["TLAN"], track);
            this->SetTagValues("lyrics", allTags["USLT"], track);
            this->SetTagValues("disc", allTags["TPOS"], track);

            /* genre. note that multiple genres may be present */

            if (this->splitGenres) {
                this->WriteSplitGenres(id3v2->properties(), id3v2->genre(), track);
            }
            else if (!allTags["TCON"].isEmpty()) {
                TagLib::ID3v2::FrameList genres = allTags["TCON"];

                TagLib::ID3v2::FrameList::ConstIterator it = genres.begin();

                for (; it != genres.end(); ++it) {
                    TagLib::String genreString = (*it)->toString();

                    if (!genreString.isEmpty()) {
                        /* note1: apparently genres will already be de-duped */
                        int numberLength = 0;
                        bool isNumber = true;

                        TagLib::String::ConstIterator charIt = genreString.begin();
                        for (; isNumber && charIt != genreString.end(); ++charIt) {
                            isNumber = (*charIt >= '0' && *charIt <= '9');

                            if (isNumber) {
                                ++numberLength;
                            }
                        }

                        if (isNumber) { /* old ID3v1 tags had numbers for genres. */
                            int genreNumber = genreString.toInt();
                            if (genreNumber >= 0 && genreNumber <= 255) {
                                genreString = TagLib::ID3v1::genre(genreNumber);
                            }
                        }
                        else {
                            if (numberLength > 0) { /* genre may start with a number. */
                                if (genreString.substr(numberLength, 1) == " ") {
                                    int genreNumber = genreString.substr(0, numberLength).toInt();
                                    if (genreNumber >= 0 && genreNumber <= 255) {
                                        this->SetTagValue("genre", TagLib::ID3v1::genre(genreNumber), track);
                                    }

                                    /* strip the number */
                                    genreString = genreString.substr(numberLength + 1);
                                }
                            }

                            if (!genreString.isEmpty()) {
                                this->SetTagValue("genre", genreString, track);
                            }
                        }
                    }
                }
            }

            /* artists */

            this->SetTagValues("artist", allTags["TPE1"], track);
            this->SetTagValues("album_artist", allTags["TPE2"], track);
            this->SetSlashSeparatedValues("conductor", allTags["TPE3"], track);
            this->SetSlashSeparatedValues("interpreted", allTags["TPE4"], track);

            /* comments, mood, and rating */

            TagLib::ID3v2::FrameList comments = allTags["COMM"];

            TagLib::ID3v2::FrameList::Iterator it = comments.begin();
            for (; it != comments.end(); ++it) {
                const TagLib::ID3v2::CommentsFrame *comment
                    = dynamic_cast<TagLib::ID3v2::CommentsFrame*> (*it);

                const auto description = comment->description();

                if (description.isEmpty()) {
                    this->SetTagValue("comment", comment->toString(), track);
                }
                else if (description == "MusicMatch_Mood") {
                    this->SetTagValue("mood", comment->toString(), track);
                }
                else if (description == "MusicMatch_Setting") {
                    this->SetTagValue("textrating", comment->toString(), track);
                }
            }

            /* thumbnail -- should come last, otherwise ::ContainsThumbnail() may
            not be reliable; the thumbnails are computed and stored at the album level
            so the album and album artist names need to have already been parsed. */

            if (!track->ContainsThumbnail()) {
                TagLib::ID3v2::FrameList pictures = allTags["APIC"];
                if (!pictures.isEmpty()) {
                    /* there can be multiple pictures, apparently. let's just use
                    the first one. */

                    const TagLib::ID3v2::AttachedPictureFrame *picture =
                        static_cast<TagLib::ID3v2::AttachedPictureFrame*>(pictures.front());

                    TagLib::ByteVector pictureData = picture->picture();
                    const long long size = pictureData.size();

                    if (size > 32 && size <= std::numeric_limits<long>::max()) {
                        track->SetThumbnail(pictureData.data(), static_cast<long>(size));
                    }
                }
            }

            return true;
        }
    }
    catch (...) {
        /* not much we can do... */
    }
    return false;
}

void TaglibMetadataReader::SetTagValue(
    const char* key,
    const TagLib::String tagString,
    MetadataWriter *track)
{
    std::string value(tagString.to8Bit(true));
    track->SetValue(key, value.c_str());
}

void TaglibMetadataReader::SetTagValue(
    const char* key,
    const char* string,
    MetadataWriter *track)
{
    std::string temp(string);
    track->SetValue(key, temp.c_str());
}

void TaglibMetadataReader::SetTagValue(
    const char* key, const int tagInt, MetadataWriter *target)
{
    target->SetValue(key, std::to_string(tagInt).c_str());
}

void TaglibMetadataReader::SetTagValues(
    const char* key,
    const TagLib::ID3v2::FrameList &frame,
    MetadataWriter *target)
{
    if (!frame.isEmpty()) {
        TagLib::ID3v2::FrameList::ConstIterator value = frame.begin();
        for ( ; value != frame.end(); ++value) {
            TagLib::String tagString = (*value)->toString();
            if(!tagString.isEmpty()) {
                std::string value(tagString.to8Bit(true));
                target->SetValue(key, value.c_str());
            }
        }
    }
}

void TaglibMetadataReader::SetSlashSeparatedValues(
    const char* key, TagLib::String tagString, MetadataWriter *track)
{
    if (!tagString.isEmpty()) {
        std::string value(tagString.to8Bit(true));
        std::vector<std::string> splitValues = str::Split(value, "/");
        std::vector<std::string>::iterator it = splitValues.begin();
        for( ; it != splitValues.end(); ++it) {
            track->SetValue(key, it->c_str());
        }
    }
}

void TaglibMetadataReader::SetSlashSeparatedValues(
    const char* key,
    const TagLib::ID3v2::FrameList &frame,
    MetadataWriter *track)
{
    if (!frame.isEmpty()) {
        TagLib::ID3v2::FrameList::ConstIterator value = frame.begin();
        for ( ; value != frame.end(); ++value) {
            TagLib::String tagString = (*value)->toString();
            this->SetSlashSeparatedValues(key, tagString, track);
        }
    }
}

void TaglibMetadataReader::SetAudioProperties(
    TagLib::AudioProperties *audioProperties, MetadataWriter *track)
{
    if (audioProperties) {
        std::string duration = std::to_string(audioProperties->lengthInSeconds());
        const int bitrate = audioProperties->bitrate();
        const int channels = audioProperties->channels();

        this->SetTagValue("duration", duration, track);

        if (bitrate) {
            this->SetTagValue("bitrate", std::to_string(bitrate), track);
        }

        if (channels) {
            this->SetTagValue("channels", std::to_string(channels), track);
        }
    }
}

int TaglibMetadataReader::ExtractRatingFromPopularimeter(const TagLib::ID3v2::FrameList& frame) {
    /* the value of this tag is: 'some_str_identifier rating=[0-255] counter=[n]' */
    if (!frame.isEmpty()) {
        TagLib::ID3v2::FrameList::ConstIterator it = frame.begin();
        for (; it != frame.end(); ++it) {
            const TagLib::String rawTagValue = (*it)->toString();
            if (!rawTagValue.isEmpty()) {
                std::string utf8TagValue(rawTagValue.to8Bit(true));
                const auto utf8TagValueParts = str::Split(utf8TagValue, " ");
                if (utf8TagValueParts.size() > 2 && utf8TagValueParts.at(1).find_first_of("rating=") == 0) {
                    const auto ratingParts = str::Split(utf8TagValueParts.at(1), "=");
                    if (ratingParts.size() == 2) {
                        const auto utf8Rating = ratingParts.at(1);
                        try {
                            const auto intRating = std::atoi(utf8Rating.c_str());
                            if (intRating > 205) { return 5; }
                            if (intRating > 154) { return 4; }
                            if (intRating > 103) { return 3; }
                            if (intRating > 52) { return 5; }
                            if (intRating > 1) { return 1; }
                        }
                        catch (...) {
                            /* invalid rating, couldn't be parsed as an int. */
                        }
                    }
                }
            }
        }
    }
    return 0;
}
