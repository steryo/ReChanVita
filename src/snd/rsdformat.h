#pragma once
#include "core.h"
#include "snd/adpcm.h"
#include <vector>

// rsdformat.h - PSX rsd sound format loaders (WAX, FAG, CLP)
// Parses the TLV block format used by Radical Sound (rsd) library
// WAX = sound effects bank, FAG = streaming music, CLP = ambient clips

namespace RsdFormat {
    // TLV block tags (from rsdLoadData switch table, RSDBACH.CPP)
    static constexpr u32 TAG_ADPCM_BLOCK = 16;  // 0x10: SPU ADPCM data block
    static constexpr u32 TAG_SAMPLE_TABLE = 17; // 0x11: per-sample descriptor table
    static constexpr u32 TAG_HEADER = 32;       // 0x20: bank header

    // Per-sample descriptor from tag=17 blocks
    struct SampleDesc {
        u32 spuAddr;     // SPU RAM address where sample lives
        u32 params;      // pitch/rate/ADSR packed field
        u32 flags;       // loop flags (0 = no loop, 0xC0000 = loop)
        u32 spuAddr2;    // duplicate of spuAddr (or loop address)
    };

    // Decoded WAX bank
    struct WaxBank {
        std::vector<std::vector<s16>> pcmSamples;   // individual decoded PCM samples
        std::vector<SampleDesc> sampleDescs;        // per-sample descriptors from tag=17
        u32 adpcmOffset = 0;
        u32 adpcmSize = 0;
        u32 numBankSamples = 0;                     // from tag=32 header
    };

    // Load a WAX file - returns decoded bank
    inline WaxBank LoadWax(const u8* fileData, u32 fileSize) {
        WaxBank bank;
        const u8* adpcmPtr = nullptr;
        u32 adpcmLen = 0;

        // Walk TLV blocks
        u32 pos = 0;
        while (pos + 8 <= fileSize) {
            u32 tag = *(const u32*)(fileData + pos);
            u32 dataSize = *(const u32*)(fileData + pos + 4);
            const u8* data = fileData + pos + 8;

            if (pos + 8 + dataSize > fileSize) break;

            if (tag == TAG_HEADER && dataSize >= 4) {
                // Header block: data[0]=numSamples, data[1]=???, data[2]=???
                bank.numBankSamples = *(const u32*)(data);
            }
            else if (tag == TAG_ADPCM_BLOCK && dataSize > 4) {
                // PSX: data[0..3] = SPU destination address, data[4..] = ADPCM data
                // rsdLoadData passes (i+3, i[1]-4) to rsdLoad, skipping the 4-byte SPU addr
                bank.adpcmOffset = *(const u32*)(data);
                adpcmPtr = data + 4;
                adpcmLen = dataSize - 4;
                bank.adpcmSize = adpcmLen;
            }
            else if (tag == TAG_SAMPLE_TABLE && dataSize >= 16) {
                // Sample table: array of {spuAddr, params, flags, spuAddr2}
                u32 numSamples = dataSize / 16;
                bank.sampleDescs.resize(numSamples);
                memcpy(bank.sampleDescs.data(), data, numSamples * 16);
            }

            pos += 8 + dataSize;
        }

        // Decode ADPCM into individual samples using descriptor SPU addresses
        // Descriptors map sample index -> SPU address within the ADPCM block.
        // Samples are NOT stored sequentially by index, so END-flag splitting won't work.
        if (adpcmPtr && adpcmLen > 0 && !bank.sampleDescs.empty()) {
            u32 spuBase = bank.adpcmOffset;
            u32 numDescs = (u32)bank.sampleDescs.size();
            bank.pcmSamples.resize(numDescs);

            for (u32 i = 0; i < numDescs; i++) {
                u32 spuAddr = bank.sampleDescs[i].spuAddr;
                if (spuAddr < spuBase) continue;
                u32 byteOff = spuAddr - spuBase;
                if (byteOff >= adpcmLen) continue;
                bank.pcmSamples[i] = SpuAdpcm::Decode(adpcmPtr + byteOff, adpcmLen - byteOff, true);
            }
        }
        else if (adpcmPtr && adpcmLen > 0) {
            // Fallback: no descriptors, split at END flags
            bank.pcmSamples = SpuAdpcm::DecodeSamples(adpcmPtr, adpcmLen);
        }

        return bank;
    }

    // Decoded CLP ambient bank
    struct ClpBank {
        struct Clip {
            std::vector<s16> pcmData;
        };
        std::vector<Clip> clips;
    };

    // Load a CLP file - simple offset table + ADPCM clips
    inline ClpBank LoadClp(const u8* fileData, u32 fileSize) {
        ClpBank bank;
        if (fileSize < 4) return bank;

        u32 numClips = *(const u32*)(fileData);
        if (numClips == 0 || numClips > 256) return bank;

        // Offset table: u32[numClips] start offsets, then u32[numClips] end offsets
        if (fileSize < 4 + numClips * 8) return bank;

        const u32* startOffsets = (const u32*)(fileData + 4);
        const u32* endOffsets = (const u32*)(fileData + 4 + numClips * 4);

        bank.clips.resize(numClips);
        for (u32 i = 0; i < numClips; i++) {
            u32 start = startOffsets[i];
            u32 end = endOffsets[i];
            if (start >= fileSize || end > fileSize || end <= start) continue;

            u32 adpcmSize = end - start;
            bank.clips[i].pcmData = SpuAdpcm::Decode(fileData + start, adpcmSize);
        }

        return bank;
    }

    // Decoded FAG music track
    struct FagTrack {
        std::vector<s16> pcmData; // interleaved stereo s16 PCM (L,R,L,R,...)
        u32 numFrames = 0;        // number of stereo frames (pcmData.size() / channels)
        u32 channels = 2;         // always stereo for FAG
        u32 sampleRate = 22050;
    };

    // FAG layout: { u32 numSongs, u32 songStarts[numSongs], u32 songEnds[numSongs] }
    // PSX rsdStream dualVoice format: each 2048-block (32KB) chunk alternates channels.
    // Even chunks (0,2,4...) = Left channel, Odd chunks (1,3,5...) = Right channel.
    // Filter state resets at each chunk boundary (block 0 of each chunk has shift=0, filter=0).
    static constexpr u32 FAG_CHUNK_BLOCKS = 2048;
    static constexpr u32 FAG_CHUNK_BYTES = FAG_CHUNK_BLOCKS * 16; // 32KB
    static constexpr u32 FAG_SAMPLES_PER_CHUNK = FAG_CHUNK_BLOCKS * 28;

    struct FagSong {
        const u8* adpcm = nullptr;
        u32 numPairs = 0;   // L/R chunk pairs; frames = numPairs * FAG_SAMPLES_PER_CHUNK
    };

    // Header parse (matches rsdMusicPlayer::Open). false = no playable song.
    inline bool LocateFagSong(const u8* fileData, u32 fileSize, u32 songIndex, FagSong& out) {
        if (fileSize < 4) return false;
        u32 numSongs = *(const u32*)(fileData);
        if (numSongs == 0 || numSongs > 64) return false;

        u32 headerSize = 4 + numSongs * 8;
        if (fileSize < headerSize) return false;

        const u32* songStarts = (const u32*)(fileData + 4);
        const u32* songEnds = (const u32*)(fileData + 4 + numSongs * 4);

        if (songIndex >= numSongs) songIndex = 0;
        u32 dataOffset = songStarts[songIndex];
        u32 dataEnd = songEnds[songIndex];
        if (dataOffset >= fileSize || dataEnd <= dataOffset) return false;
        if (dataEnd > fileSize) dataEnd = fileSize;

        const u32 numChunks = ((dataEnd - dataOffset) / 16) / FAG_CHUNK_BLOCKS;
        out.adpcm = fileData + dataOffset;
        out.numPairs = numChunks / 2;
        return out.numPairs > 0;
    }

    // Decodes every L/R chunk pair straight into interleaved stereo `dst`
    // (numPairs * FAG_SAMPLES_PER_CHUNK frames). The old path decoded all chunks
    // into per-chunk vectors first and then interleaved into a second buffer of
    // the same size: 2x the track's PCM at peak, which on the Vita's 128 MiB heap
    // was enough to fail the level-music preload (bad_alloc, 2026-11-28).
    // Same output: per-chunk filter state, and a trailing unpaired chunk was never
    // used by the old interleave either.
    inline void DecodeFagInterleaved(const FagSong& song, s16* dst) {
        for (u32 p = 0; p < song.numPairs; p++) {
            for (u32 side = 0; side < 2; side++) {
                const u8* chunkBase = song.adpcm + (p * 2 + side) * FAG_CHUNK_BYTES;
                s16* out = dst + (size_t)p * FAG_SAMPLES_PER_CHUNK * 2 + side;
                s32 prev0 = 0, prev1 = 0;
                for (u32 b = 0; b < FAG_CHUNK_BLOCKS; b++) {
                    s16 blockOut[28];
                    SpuAdpcm::DecodeBlock(chunkBase + b * 16, blockOut, prev0, prev1);
                    for (u32 i = 0; i < 28; i++) {
                        out[(b * 28 + i) * 2] = blockOut[i];
                    }
                }
            }
        }
    }

    // Load a FAG file - streaming music with whole-chunk stereo interleave
    inline FagTrack LoadFag(const u8* fileData, u32 fileSize, u32 songIndex = 0) {
        FagTrack track;
        FagSong song;
        if (!LocateFagSong(fileData, fileSize, songIndex, song)) return track;

        track.numFrames = song.numPairs * FAG_SAMPLES_PER_CHUNK;
        track.channels = 2;
        track.pcmData.resize(track.numFrames * 2);
        DecodeFagInterleaved(song, track.pcmData.data());
        return track;
    }

    // Same decode into a new[] buffer for AudioEngine::AdoptSample (no copy).
    // Returns nullptr when there is no playable song. Caller owns the buffer.
    inline s16* LoadFagOwned(const u8* fileData, u32 fileSize, u32& outFrames, u32 songIndex = 0) {
        outFrames = 0;
        FagSong song;
        if (!LocateFagSong(fileData, fileSize, songIndex, song)) return nullptr;

        outFrames = song.numPairs * FAG_SAMPLES_PER_CHUNK;
        s16* pcm = new s16[(size_t)outFrames * 2];
        DecodeFagInterleaved(song, pcm);
        return pcm;
    }
}
