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

#pragma once

#include <libaegisub/exception.h>
#include <libaegisub/fs.h>

#include <atomic>
#include <concepts>
#include <memory>
#include <vector>

namespace agi {
class AudioProvider {
protected:
	int channels = 0;

	/// Speaker positions of the channels, as a mask of the bits used by WAVE
	/// files and FFmpeg. The channels are in the order of their bits. 0 if unknown.
	uint64_t channel_layout = 0;

	/// Total number of sample frames.
	///
	/// In our terminology, a sample is a single (e.g. 16-bit) number,
	/// while a sample frame is the collection of all samples at a given point in time,
	/// consisting of one sample per channel.
	int64_t num_sample_frames = 0;

	/// Sample frames which have been decoded and can be fetched with FillBuffer
	/// Only applicable for the cache providers
	std::atomic<int64_t> decoded_sample_frames{0};
	int sample_rate = 0;		/// sample frames per second
	int bytes_per_sample = 0;
	bool float_samples = false;

	virtual void FillBuffer(void *buf, int64_t start, int64_t count) const = 0;

	void ZeroFill(void *buf, int64_t count) const;

public:
	virtual ~AudioProvider() = default;

	void GetAudio(void *buf, int64_t start, int64_t count) const;
	void GetAudioWithVolume(void *buf, int64_t start, int64_t count, double volume) const;

	int64_t GetNumSampleFrames()     const { return num_sample_frames; }
	int64_t GetDecodedSampleFrames() const { return decoded_sample_frames; }
	int     GetSampleRate()     const { return sample_rate; }
	int     GetBytesPerSample() const { return bytes_per_sample; }
	int     GetChannels()       const { return channels; }
	uint64_t GetChannelLayout() const { return channel_layout; }
	bool    AreSamplesFloat()   const { return float_samples; }

	/// Does this provider benefit from external caching?
	virtual bool NeedsCache() const { return false; }
};

/// Helper base class for an audio provider which wraps another provider
/// Has ownership of the inner provider by default, but can also use a non-owning pointer instead.
template<class Source = std::unique_ptr<AudioProvider>>
requires requires (Source source) { { *source } -> std::convertible_to<AudioProvider &>; }
class AudioProviderWrapper : public AudioProvider {
protected:
	Source source;
public:
	AudioProviderWrapper(Source src)
	: source(std::move(src))
	{
		channels = source->GetChannels();
		channel_layout = source->GetChannelLayout();
		num_sample_frames = source->GetNumSampleFrames();
		decoded_sample_frames = source->GetDecodedSampleFrames();
		sample_rate = source->GetSampleRate();
		bytes_per_sample = source->GetBytesPerSample();
		float_samples = source->AreSamplesFloat();
	}
};

DEFINE_EXCEPTION(AudioProviderError, Exception);

/// Error of some sort occurred while decoding a frame
DEFINE_EXCEPTION(AudioDecodeError, AudioProviderError);

/// This provider could not find any audio data in the file
DEFINE_EXCEPTION(AudioDataNotFound, AudioProviderError);

class BackgroundRunner;

std::unique_ptr<AudioProvider> CreateDummyAudioProvider(agi::fs::path const& filename, BackgroundRunner *);
std::unique_ptr<AudioProvider> CreatePCMAudioProvider(agi::fs::path const& filename, BackgroundRunner *);

/// Convert to 16-bit audio with at most two channels and a sample rate of at least 32 kHz
std::unique_ptr<AudioProvider> CreateConvertAudioProvider(std::unique_ptr<AudioProvider> source_provider);
std::unique_ptr<AudioProvider> CreateMonoDownmixAudioProvider(AudioProvider *source_provider);
std::unique_ptr<AudioProvider> CreateLockAudioProvider(std::unique_ptr<AudioProvider> source_provider);
std::unique_ptr<AudioProvider> CreateHDAudioProvider(std::unique_ptr<AudioProvider> source_provider,
                                                     agi::fs::path const& dir);
std::unique_ptr<AudioProvider> CreateRAMAudioProvider(std::unique_ptr<AudioProvider> source_provider);

void SaveAudioClip(AudioProvider const& provider, agi::fs::path const& path, int start_time, int end_time);
}
