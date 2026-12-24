// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include "libaegisub/audio/provider.h"

#include <libaegisub/endian.h>
#include <libaegisub/log.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <ranges>
#include <span>

using namespace agi;

/// Anything integral -> 16 bit signed machine-endian audio converter
namespace {
int64_t AssembleSample(std::span<uint8_t> data) {
	const auto accumulate_bytes = [](auto view) {
		return std::accumulate(view.begin(), view.end(), int64_t{0},
			[](int64_t acc, uint8_t value) {
				return (acc << 8) + value;
			});
	};

	if (endian::IsBigEndian)
		return accumulate_bytes(data);

	return accumulate_bytes(data | std::views::reverse);
}

template<class Target>
class BitdepthConvertAudioProvider final : public AudioProviderWrapper<> {
	int src_bytes_per_sample;
	mutable std::vector<uint8_t> src_buf;

public:
	BitdepthConvertAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		if (bytes_per_sample > 8)
			throw AudioProviderError("Audio format converter: audio with bitdepths greater than 64 bits/sample is currently unsupported");

		src_bytes_per_sample = bytes_per_sample;
		bytes_per_sample = sizeof(Target);
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		src_buf.resize(count * src_bytes_per_sample * channels);
		source->GetAudio(src_buf.data(), start, count);

		auto dest = static_cast<int16_t*>(buf);

		for (int64_t i = 0; i < count * channels; ++i) {
			int64_t sample = 0;

			// 8 bits per sample is assumed to be unsigned with a bias of 127,
			// while everything else is assumed to be signed with zero bias
			if (src_bytes_per_sample == 1)
				sample = src_buf[i] - 128;
			else {
				sample = AssembleSample(std::span(src_buf.data() + i * src_bytes_per_sample, src_bytes_per_sample));
			}

			if (src_bytes_per_sample > static_cast<int>(sizeof(Target)))
				sample /= 1LL << (src_bytes_per_sample - sizeof(Target)) * 8;
			else if (src_bytes_per_sample < static_cast<int>(sizeof(Target)))
				sample *=  1LL << (sizeof(Target) - src_bytes_per_sample ) * 8;

			dest[i] = static_cast<Target>(sample);
		}
	}
};

/// Floating point -> 16 bit signed machine-endian audio converter
template<class Source, class Target>
class FloatConvertAudioProvider final : public AudioProviderWrapper<> {
	mutable std::vector<Source> src_buf;

public:
	FloatConvertAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		bytes_per_sample = sizeof(Target);
		float_samples = false;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		src_buf.resize(count * channels);
		source->GetAudio(&src_buf[0], start, count);

		auto dest = static_cast<Target*>(buf);

		for (int i = 0; i < count * channels; ++i) {
			Source expanded;
			if (src_buf[i] < 0)
				expanded = static_cast<Target>(-src_buf[i] * std::numeric_limits<Target>::min() - 0.5);
			else
				expanded = static_cast<Target>(src_buf[i] * std::numeric_limits<Target>::max() + 0.5);

			dest[i] = expanded < std::numeric_limits<Target>::min() ? std::numeric_limits<Target>::min() :
			          expanded > std::numeric_limits<Target>::max() ? std::numeric_limits<Target>::max() :
			                                                          static_cast<Target>(expanded);
		}
	}
};

/// Speaker positions, with the values used by WAVE files and FFmpeg
enum Speaker : uint64_t {
	FrontLeft          = 0x1,
	FrontRight         = 0x2,
	FrontCenter        = 0x4,
	LowFrequency       = 0x8,
	BackLeft           = 0x10,
	BackRight          = 0x20,
	FrontLeftOfCenter  = 0x40,
	FrontRightOfCenter = 0x80,
	BackCenter         = 0x100,
	SideLeft           = 0x200,
	SideRight          = 0x400,
	TopFrontLeft       = 0x1000,
	TopFrontRight      = 0x4000,
	TopBackLeft        = 0x8000,
	TopBackRight       = 0x20000,
};

struct StereoGain {
	float left;
	float right;
};

/// How much of a channel goes into each side when downmixing to stereo
///
/// For 5.1 audio these are the coefficients given for downmixing to stereo in
/// ITU-R BS.775-4, Annex 4: the center and surround channels are mixed in at
/// -3 dB (1/sqrt(2)). The LFE channel isn't part of the downmix.
///
/// BS.775 doesn't cover larger layouts, so for those this does the same as the
/// default matrix of FFmpeg's libswresample (auto_matrix in rematrix.c), which
/// extends the above. Side and back channels both count as surround channels,
/// and a back center channel is a surround channel split between both sides
/// at a further -3 dB. The top back channels, which libswresample drops, are
/// treated like the top front ones.
///
/// Unlike libswresample, this doesn't scale the result down so that it can't
/// clip, as that makes the dialogue in the center channel very quiet: 0.29
/// rather than 0.71 for 5.1. Real audio rarely has every channel at full
/// volume at once, so clipping isn't much of a problem in practice.
///
/// Averaging the resulting left and right gives the mono downmix: 0.5 for
/// front left and right, 0.71 for center, and 0.35 for each surround channel.
/// This is BS.775's mono downmix, but 3 dB quieter so that stereo audio is
/// simply averaged.
StereoGain GetStereoGain(uint64_t speaker) {
	constexpr float minus_3db = 0.70710678f;
	switch (speaker) {
		case FrontLeft:
		case FrontLeftOfCenter:  return {1.f, 0.f};
		case FrontRight:
		case FrontRightOfCenter: return {0.f, 1.f};
		case FrontCenter:        return {minus_3db, minus_3db};
		case SideLeft:
		case BackLeft:
		case TopFrontLeft:
		case TopBackLeft:        return {minus_3db, 0.f};
		case SideRight:
		case BackRight:
		case TopFrontRight:
		case TopBackRight:       return {0.f, minus_3db};
		case BackCenter:         return {minus_3db * minus_3db, minus_3db * minus_3db};
		default:                 return {0.f, 0.f};
	}
}

/// The usual layout for a number of channels, or 0 if there isn't one
uint64_t GetDefaultChannelLayout(int channels) {
	constexpr uint64_t surround = FrontLeft | FrontRight | FrontCenter;
	switch (channels) {
		case 3: return surround;
		case 4: return FrontLeft | FrontRight | BackLeft | BackRight;
		case 5: return surround | BackLeft | BackRight;
		case 6: return surround | LowFrequency | BackLeft | BackRight;
		case 7: return surround | LowFrequency | BackCenter | SideLeft | SideRight;
		case 8: return surround | LowFrequency | BackLeft | BackRight | SideLeft | SideRight;
		default: return 0;
	}
}

/// Surround 16-bit signed machine-endian -> stereo 16-bit signed machine-endian converter
class StereoDownmixAudioProvider final : public AudioProviderWrapper<> {
	/// Gain for each source channel
	std::vector<StereoGain> gains;
	mutable std::vector<int16_t> src_buf;

public:
	StereoDownmixAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		if (std::popcount(channel_layout) != channels)
			channel_layout = GetDefaultChannelLayout(channels);

		for (uint64_t remaining = channel_layout; remaining; remaining &= remaining - 1)
			gains.push_back(GetStereoGain(remaining & -remaining));

		// Average all of the channels if there's no telling what they are
		if (gains.empty())
			gains.assign(channels, {1.f / channels, 1.f / channels});

		channels = 2;
		channel_layout = FrontLeft | FrontRight;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		src_buf.resize(count * gains.size());
		source->GetAudio(src_buf.data(), start, count);

		auto to_sample = [](float value) {
			using limits = std::numeric_limits<int16_t>;
			return static_cast<int16_t>(std::lrint(std::clamp<float>(value, limits::min(), limits::max())));
		};

		auto src = src_buf.data();
		auto dst = static_cast<int16_t *>(buf);
		for (int64_t i = 0; i < count; ++i) {
			float left = 0.f, right = 0.f;
			for (auto gain : gains) {
				left += *src * gain.left;
				right += *src * gain.right;
				++src;
			}
			*dst++ = to_sample(left);
			*dst++ = to_sample(right);
		}
	}
};

/// Non-mono 16-bit signed machine-endian -> mono 16-bit signed machine endian converter
///
/// The channels are just averaged together, as CreateConvertAudioProvider has
/// already downmixed surround audio to stereo.
///
/// Unlike the other provider wrappers this wrapper does not take ownership of the inner provider:
/// The downmix provider is instantiated by consumers (which only get a view of the active provider),
/// while the other conversion providers are instantiated by the audio provider factory and stored in the Project.
///
/// For now we can still keep track of all the ownerships like this; if it gets even more complicated,
/// we can give up and switch to just using shared_ptrs everywhere.
class DownmixAudioProvider final : public AudioProviderWrapper<AudioProvider *> {
	int src_channels;
	mutable std::vector<int16_t> src_buf;

public:
	DownmixAudioProvider(AudioProvider *src) : AudioProviderWrapper(src) {
		src_channels = channels;
		channels = 1;
		channel_layout = FrontCenter;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		if (src_channels == 1)
			return source->GetAudio(buf, start, count);

		src_buf.resize(count * src_channels);
		source->GetAudio(&src_buf[0], start, count);

		auto dst = static_cast<int16_t*>(buf);
		// Just average the channels together
		while (count-- > 0) {
			int sum = 0;
			for (int c = 0; c < src_channels; ++c)
				sum += src_buf[count * src_channels + c];
			dst[count] = static_cast<int16_t>(sum / src_channels);
		}
	}
};

/// Sample doubler with linear interpolation for the samples provider
/// Requires 16-bit input
class SampleDoublingAudioProvider final : public AudioProviderWrapper<> {
public:
	SampleDoublingAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		sample_rate *= 2;
		num_sample_frames *= 2;
		decoded_sample_frames = decoded_sample_frames * 2;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		int16_t *src, *dst = static_cast<int16_t *>(buf);

		// We need to always get at least two samples to be able to interpolate
		std::vector<int16_t> srcbuf;
		if (count == 1) {
			srcbuf.resize(2 * channels);

			source->GetAudio(srcbuf.data(), start / 2, 2);
			src = srcbuf.data();
		}
		else {
			source->GetAudio(buf, start / 2, (start + count) / 2 - start / 2 + 1);
			src = dst;
		}

		// walking backwards so that the conversion can be done in place
		for (; count > 0; --count) {
			auto src_index = (start + count - 1) / 2 - start / 2;
			auto i = count - 1;

			for (int channel = 0; channel < channels; channel++) {
				if ((start + i) & 1)
					dst[i * channels + channel] = (int16_t)(((int32_t)src[src_index * channels + channel] + src[(src_index + 1) * channels + channel]) / 2);
				else
					dst[i * channels + channel] = src[src_index * channels + channel];
			}
		}
	}
};
}

namespace agi {
std::unique_ptr<AudioProvider> CreateConvertAudioProvider(std::unique_ptr<AudioProvider> provider) {
	// Ensure 16-bit audio with proper endianness
	if (provider->AreSamplesFloat()) {
		LOG_D("audio_provider") << "Converting float to S16";
		if (provider->GetBytesPerSample() == sizeof(float))
			provider = std::make_unique<FloatConvertAudioProvider<float, int16_t>>(std::move(provider));
		else
			provider = std::make_unique<FloatConvertAudioProvider<double, int16_t>>(std::move(provider));
	}
	if (provider->GetBytesPerSample() != 2) {
		LOG_D("audio_provider") << "Converting " << provider->GetBytesPerSample() << " bytes per sample or wrong endian to S16";
		provider = std::make_unique<BitdepthConvertAudioProvider<int16_t>>(std::move(provider));
	}

	// Not all players support surround audio
	if (provider->GetChannels() > 2) {
		LOG_D("audio_provider") << "Downmixing to stereo from " << provider->GetChannels() << " channels";
		provider = std::make_unique<StereoDownmixAudioProvider>(std::move(provider));
	}

	// Some players don't like low sample rate audio
	while (provider->GetSampleRate() < 32000) {
		LOG_D("audio_provider") << "Doubling sample rate";
		provider = std::make_unique<SampleDoublingAudioProvider>(std::move(provider));
	}

	return provider;
}

std::unique_ptr<AudioProvider> CreateMonoDownmixAudioProvider(AudioProvider *provider) {
	return std::make_unique<DownmixAudioProvider>(provider);
}

}
