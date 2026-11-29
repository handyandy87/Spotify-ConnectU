#include "TrackFiles.h"

#include "Clock.h"
#include "ConnectProto.h"
#include "Protobuf.h"

#include <cstdio>
#include <cstring>

namespace App {

namespace {

constexpr const char* kDigits = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

int64_t zigzag64(uint64_t value)
{
    return static_cast<int64_t>(value >> 1) ^ -static_cast<int64_t>(value & 1);
}

// Days from 1970-01-01 to the date, by the civil calendar.
int64_t daysFromCivil(int64_t year, int64_t month, int64_t day)
{
    year -= month <= 2;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t yoe = year - era * 400;
    int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// A Date message: year 1, month 2, day 3, hour 4, minute 5.
int64_t dateSeconds(const ProtoField& field)
{
    uint64_t year = 0, month = 1, day = 1, hour = 0, minute = 0;
    protoFindVarint(field.data, field.size, 1, year);
    protoFindVarint(field.data, field.size, 2, month);
    protoFindVarint(field.data, field.size, 3, day);
    protoFindVarint(field.data, field.size, 4, hour);
    protoFindVarint(field.data, field.size, 5, minute);
    if (year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59)
        return 0;
    return daysFromCivil(static_cast<int64_t>(year), static_cast<int64_t>(month), static_cast<int64_t>(day)) * 86400
        + static_cast<int64_t>(hour) * 3600 + static_cast<int64_t>(minute) * 60;
}

bool readAudioFile(const ProtoField& field, AudioFileRef& out)
{
    ProtoField id;
    uint64_t format = 0;
    if (!protoFindBytes(field.data, field.size, 1, id) || id.size != sizeof(out.id))
        return false;
    if (!protoFindVarint(field.data, field.size, 2, format))
        return false;
    memcpy(out.id, id.data, sizeof(out.id));
    out.format = static_cast<uint32_t>(format);
    return true;
}

bool readRestriction(const ProtoField& field, TrackRestriction& out)
{
    ProtoReader reader(field);
    ProtoField item;
    while (reader.next(item)) {
        if (item.number == 5 && item.wireType == 2 && out.catalogues.size() < 16)
            out.catalogues.push_back(protoText(item));
        else if (item.number == 2 && item.wireType == 2) {
            out.countriesAllowed = protoText(item);
            out.hasAllowed = true;
        } else if (item.number == 3 && item.wireType == 2) {
            out.countriesForbidden = protoText(item);
            out.hasForbidden = true;
        }
    }
    return !reader.failed();
}

// An Episode reads the same way with its restrictions at 75 and no alternatives.
bool parseTrackAt(const uint8_t* data, size_t size, PlayableTrack& out, bool alternatives, bool episode = false)
{
    const uint32_t restrictionField = episode ? 75 : 11;
    out = PlayableTrack();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 2) {
            if (field.size != 16)
                return false;
            out.gid.assign(field.data, field.data + field.size);
        } else if (field.number == 7 && field.wireType == 0)
            out.durationMs = zigzag64(field.value);
        else if (field.number == restrictionField && field.wireType == 2 && out.restrictions.size() < kMaxRestrictions) {
            TrackRestriction restriction;
            if (!readRestriction(field, restriction))
                return false;
            out.restrictions.push_back(restriction);
        } else if (field.number == 12 && field.wireType == 2 && out.files.size() < kMaxAudioFiles) {
            AudioFileRef file;
            if (readAudioFile(field, file))
                out.files.push_back(file);
        } else if (field.number == 13 && field.wireType == 2 && alternatives && !episode && out.alternatives.size() < kMaxAlternatives) {
            PlayableTrack alternative;
            if (parseTrackAt(field.data, field.size, alternative, false))
                out.alternatives.push_back(alternative);
        } else if (field.number == 38 && field.wireType == 2 && !episode && out.videos.size() < kMaxVideos) {
            ProtoField video;
            if (out.videoMessages.size() < kMaxVideos)
                out.videoMessages.emplace_back(field.data, field.data + field.size);
            if (protoFindBytes(field.data, field.size, 1, video) && video.size == 16)
                out.videos.emplace_back(video.data, video.data + video.size);
        } else if (field.number == 17 && field.wireType == 0 && !episode)
            out.earliestLive = static_cast<int64_t>(field.value);
        else if (field.number == 19 && field.wireType == 2 && !episode && out.availableFrom.size() < 16) {
            ProtoField start;
            out.availableFrom.push_back(protoFindBytes(field.data, field.size, 2, start) ? dateSeconds(start) : 0);
        }
    }
    return !reader.failed() && out.gid.size() == 16;
}

bool hasCountry(const std::string& list, const std::string& country)
{
    if (country.size() != 2)
        return false;
    for (size_t at = 0; at + 2 <= list.size(); at += 2) {
        if (list.compare(at, 2, country) == 0)
            return true;
    }
    return false;
}

} // namespace

bool gidFromUri(const std::string& uri, uint8_t gid[16])
{
    if (!isSpotifyUri(uri, "track") && !isSpotifyUri(uri, "episode"))
        return false;
    const std::string id = uri.substr(uri.size() - 22);
    // The id is one big-endian 128-bit number in base 62.
    uint8_t number[16] = { };
    for (char c : id) {
        const char* at = strchr(kDigits, c);
        if (!at || !c)
            return false;
        uint32_t carry = static_cast<uint32_t>(at - kDigits);
        for (int i = 15; i >= 0; --i) {
            uint32_t value = number[i] * 62u + carry;
            number[i] = static_cast<uint8_t>(value);
            carry = value >> 8;
        }
        if (carry)
            return false;
    }
    memcpy(gid, number, 16);
    return true;
}

bool parsePlayableTrack(const uint8_t* data, size_t size, PlayableTrack& out)
{
    return parseTrackAt(data, size, out, true);
}

bool findPlayableTrack(const uint8_t* data, size_t size, const std::string& uri, PlayableTrack& out)
{
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number != 2 || field.wireType != 2)
            continue;
        uint64_t kind = 0;
        protoFindVarint(field.data, field.size, 2, kind);
        bool episode = isSpotifyUri(uri, "episode");
        if (kind != (episode ? kExtensionEpisodeV4Kind : kExtensionTrackV4))
            continue;
        ProtoReader array(field);
        ProtoField entry;
        while (array.next(entry)) {
            if (entry.number != 3 || entry.wireType != 2)
                continue;
            uint64_t status = 0;
            std::string entryUri;
            ProtoField any;
            bool hasAny = false;
            ProtoReader item(entry);
            ProtoField part;
            while (item.next(part)) {
                if (part.number == 1 && part.wireType == 2)
                    protoFindVarint(part.data, part.size, 1, status);
                else if (part.number == 2 && part.wireType == 2)
                    entryUri = protoText(part);
                else if (part.number == 3 && part.wireType == 2) {
                    any = part;
                    hasAny = true;
                }
            }
            ProtoField value;
            if (item.failed() || status != 200 || !hasAny || entryUri != uri || !protoFindBytes(any.data, any.size, 2, value))
                continue;
            if (parseTrackAt(value.data, value.size, out, true, episode))
                return true;
        }
    }
    return false;
}

std::vector<uint32_t> oggOrder(int bitrate)
{
    if (bitrate <= 96)
        return { kFormatOggVorbis96, kFormatOggVorbis160, kFormatOggVorbis320 };
    if (bitrate >= 320)
        return { kFormatOggVorbis320, kFormatOggVorbis160, kFormatOggVorbis96 };
    return { kFormatOggVorbis160, kFormatOggVorbis96, kFormatOggVorbis320 };
}

const AudioFileRef* pickFile(const PlayableTrack& track, int bitrate)
{
    for (uint32_t format : oggOrder(bitrate)) {
        for (auto& file : track.files) {
            if (file.format == format)
                return &file;
        }
    }
    return nullptr;
}

int formatKbps(uint32_t format)
{
    switch (format) {
    case kFormatOggVorbis96: return 96;
    case kFormatOggVorbis160: return 160;
    case kFormatOggVorbis320: return 320;
    }
    return 0;
}

const char* availabilityName(Availability availability)
{
    switch (availability) {
    case Availability::Playable: return "playable";
    case Availability::NoDuration: return "no duration";
    case Availability::Embargo: return "embargo";
    case Availability::NotWhitelisted: return "not allowed in the country";
    case Availability::Blacklisted: return "forbidden in the country";
    case Availability::NoOggFile: return "no Ogg Vorbis file";
    }
    return "?";
}

std::string dateText(int64_t seconds)
{
    int64_t days = (seconds >= 0 ? seconds : seconds - 86399) / 86400 + 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t dayOfEra = days - era * 146097;
    int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    int64_t shifted = (5 * dayOfYear + 2) / 153;
    int64_t day = dayOfYear - (153 * shifted + 2) / 5 + 1;
    int64_t month = shifted < 10 ? shifted + 3 : shifted - 9;
    char text[24];
    snprintf(text, sizeof(text), "%04lld-%02lld-%02lld", static_cast<long long>(unixYear(seconds)), static_cast<long long>(month),
        static_cast<long long>(day));
    return text;
}

Availability availability(const PlayableTrack& track, const std::string& country, const std::string& catalogue, int64_t nowSeconds,
    int bitrate, std::string* why)
{
    auto say = [why](const std::string& text) {
        if (why)
            *why += (why->empty() ? "" : ", ") + text;
    };
    if (track.durationMs <= 0) {
        say("duration " + std::to_string(track.durationMs));
        return Availability::NoDuration;
    }
    bool datesKnown = nowSeconds >= kTrustedClockFloor;
    if (!datesKnown && (track.earliestLive || !track.availableFrom.empty()))
        say("release dates not checked, the clock says " + std::to_string(unixYear(nowSeconds)));
    if (datesKnown && track.earliestLive && nowSeconds < track.earliestLive) {
        say("earliest_live_timestamp " + dateText(track.earliestLive) + " is after now " + dateText(nowSeconds));
        return Availability::Embargo;
    }
    if (datesKnown && !track.availableFrom.empty()) {
        bool started = false;
        int64_t first = 0;
        for (int64_t start : track.availableFrom) {
            started = started || start <= nowSeconds;
            if (!first || start < first)
                first = start;
        }
        if (!started) {
            say("availability start " + dateText(first) + " is after now " + dateText(nowSeconds) + ", "
                + std::to_string(track.availableFrom.size()) + " start dates");
            return Availability::Embargo;
        }
    }
    const std::string ours = catalogue.empty() ? "premium" : catalogue;
    bool countryKnown = country.size() == 2;
    for (auto& restriction : track.restrictions) {
        bool applies = false;
        for (auto& name : restriction.catalogues)
            applies = applies || name == ours;
        if (!applies)
            continue;
        if (!countryKnown) {
            if (restriction.hasAllowed || restriction.hasForbidden)
                say("restriction for catalogue " + ours + " not applied, no country yet");
            break;
        }
        if (restriction.hasAllowed && !hasCountry(restriction.countriesAllowed, country)) {
            say("restriction for catalogue " + ours + ": countries_allowed lists " + std::to_string(restriction.countriesAllowed.size() / 2)
                + ", the account's isn't one");
            return Availability::NotWhitelisted;
        }
        if (restriction.hasForbidden && hasCountry(restriction.countriesForbidden, country)) {
            say("restriction for catalogue " + ours + ": countries_forbidden lists " + std::to_string(restriction.countriesForbidden.size() / 2)
                + ", the account's is one");
            return Availability::Blacklisted;
        }
        break;
    }
    if (!pickFile(track, bitrate)) {
        say(std::to_string(track.files.size()) + " files, none Ogg Vorbis");
        return Availability::NoOggFile;
    }
    return Availability::Playable;
}

Availability choosePlayable(const PlayableTrack& track, const std::string& country, const std::string& catalogue, int64_t nowSeconds,
    int bitrate, PlayableTrack& out, bool& alternative, std::string* why)
{
    alternative = false;
    Availability own = availability(track, country, catalogue, nowSeconds, bitrate, why);
    if (own == Availability::Playable) {
        out = track;
        out.alternatives.clear();
        return own;
    }
    for (auto& candidate : track.alternatives) {
        // An alternative without a length of its own plays for the original's.
        PlayableTrack copy = candidate;
        if (copy.durationMs <= 0)
            copy.durationMs = track.durationMs;
        if (availability(copy, country, catalogue, nowSeconds, bitrate) == Availability::Playable) {
            out = copy;
            alternative = true;
            return Availability::Playable;
        }
    }
    return own;
}

} // namespace App
