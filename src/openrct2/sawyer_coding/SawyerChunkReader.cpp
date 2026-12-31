/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "SawyerChunkReader.h"
#include "../core/Endianness.h"

#include "../core/IStream.hpp"
#include "../core/Memory.hpp"
#include "../core/MemoryStream.h"
#include "../core/Numerics.hpp"

#include <cstring>

#ifdef __amigaos__
    #include "../platform/AmigaTrace.h"
#endif
uint32_t gChunkStat[3] = {}; // chunk file read ms, decode ms, compressed bytes read (counted on the Amiga)

namespace OpenRCT2::SawyerCoding
{
    // Allow chunks to be uncompressed to a maximum of 16 MiB
    constexpr size_t kMaxUncompressedChunkSize = 16 * 1024 * 1024;

    constexpr const char* kExceptionMessageCorruptChunkSize = "Corrupt chunk size.";
    constexpr const char* kExceptionMessageCorruptRLE = "Corrupt RLE compression data.";
    constexpr const char* kExceptionMessageDestinationTooSmall = "Chunk data larger than allocated destination capacity.";
    constexpr const char* kExceptionMessageInvalidChunkEncoding = "Invalid chunk encoding.";
    constexpr const char* kExceptionMessageZeroSizedChunk = "Encountered zero-sized chunk.";

    static MemoryStream DecodeChunk(const void* src, const ChunkHeader& header);

    SawyerChunkReader::SawyerChunkReader(IStream* stream)
        : _stream(stream)
    {
    }

    void SawyerChunkReader::SkipChunk()
    {
        uint64_t originalPosition = _stream->GetPosition();
        try
        {
            auto header = _stream->ReadValue<ChunkHeader>();
            // ReadValue already calls ChunkHeader::LittleEndianToHost.
            _stream->Seek(header.length, STREAM_SEEK_CURRENT);
        }
        catch (const std::exception&)
        {
            // Rewind stream back to original position
            _stream->SetPosition(originalPosition);
            throw;
        }
    }

    std::shared_ptr<SawyerChunk> SawyerChunkReader::ReadChunk()
    {
        uint64_t originalPosition = _stream->GetPosition();
        try
        {
            auto header = _stream->ReadValue<ChunkHeader>();
            // ReadValue already calls ChunkHeader::LittleEndianToHost.
            if (header.length >= kMaxUncompressedChunkSize)
                throw SawyerChunkException(kExceptionMessageCorruptChunkSize);

            switch (header.encoding)
            {
                case ChunkEncoding::none:
                case ChunkEncoding::rle:
                case ChunkEncoding::rleCompressed:
                case ChunkEncoding::rotate:
                {
                    auto compressedData = std::make_unique_for_overwrite<uint8_t[]>(header.length);
#ifdef __amigaos__
                    const uint32_t tRead = amiga_ticks_us();
#endif
                    if (_stream->TryRead(compressedData.get(), header.length) != header.length)
                    {
                        throw SawyerChunkException(kExceptionMessageCorruptChunkSize);
                    }
#ifdef __amigaos__
                    const uint32_t tDecode = amiga_ticks_us();
                    gChunkStat[0] += (tDecode - tRead) / 1000;
                    gChunkStat[2] += header.length;
#endif

                    auto buffer = DecodeChunk(compressedData.get(), header);
#ifdef __amigaos__
                    gChunkStat[1] += (amiga_ticks_us() - tDecode) / 1000;
#endif
                    if (buffer.GetLength() == 0)
                    {
                        throw SawyerChunkException(kExceptionMessageZeroSizedChunk);
                    }

                    return std::make_shared<SawyerChunk>(static_cast<ChunkEncoding>(header.encoding), std::move(buffer));
                }
                default:
                    throw SawyerChunkException(kExceptionMessageInvalidChunkEncoding);
            }
        }
        catch (const std::exception&)
        {
            // Rewind stream back to original position
            _stream->SetPosition(originalPosition);
            throw;
        }
    }

    std::shared_ptr<SawyerChunk> SawyerChunkReader::ReadChunkTrack()
    {
        uint64_t originalPosition = _stream->GetPosition();
        try
        {
            // Remove 4 as we don't want to touch the checksum at the end of the file
            int64_t compressedDataLength64 = _stream->GetLength() - _stream->GetPosition() - 4;
            if (compressedDataLength64 < 0 || compressedDataLength64 > std::numeric_limits<uint32_t>::max())
            {
                throw SawyerChunkException(kExceptionMessageZeroSizedChunk);
            }
            uint32_t compressedDataLength = compressedDataLength64;
            auto compressedData = std::make_unique_for_overwrite<uint8_t[]>(compressedDataLength);

            if (_stream->TryRead(compressedData.get(), compressedDataLength) != compressedDataLength)
            {
                throw SawyerChunkException(kExceptionMessageCorruptChunkSize);
            }

            ChunkHeader header{ ChunkEncoding::rle, compressedDataLength };
            auto buffer = DecodeChunk(compressedData.get(), header);
            if (buffer.GetLength() == 0)
            {
                throw SawyerChunkException(kExceptionMessageZeroSizedChunk);
            }
            return std::make_shared<SawyerChunk>(ChunkEncoding::rle, std::move(buffer));
        }
        catch (const std::exception&)
        {
            // Rewind stream back to original position
            _stream->SetPosition(originalPosition);
            throw;
        }
    }

    void SawyerChunkReader::ReadChunk(void* dst, size_t length)
    {
        auto chunk = ReadChunk();
        auto chunkData = static_cast<const uint8_t*>(chunk->GetData());
        auto chunkLength = chunk->GetLength();
        if (chunkLength > length)
        {
            std::memcpy(dst, chunkData, length);
        }
        else
        {
            std::memcpy(dst, chunkData, chunkLength);
            auto remainingLength = length - chunkLength;
            if (remainingLength > 0)
            {
                auto offset = static_cast<uint8_t*>(dst) + chunkLength;
                std::fill_n(offset, remainingLength, 0x00);
            }
        }
    }

    // Most runs are a few bytes: for those a call to memset() or memcpy() costs more than the run.
#if defined(__GNUC__) && !defined(__clang__)
    __attribute__((optimize("no-tree-loop-distribute-patterns", "no-tree-vectorize")))
#endif
    static uint8_t* UnpackRLE(const uint8_t* src, const uint8_t* end, uint8_t* dst)
    {
        constexpr uint32_t kLongRun = 32;
        while (src < end)
        {
            const uint32_t code = *src++;
            if (code & 128)
            {
                uint32_t count = 257 - code;
                const uint8_t value = *src++;
                if (count >= kLongRun)
                {
                    std::memset(dst, value, count);
                    dst += count;
                }
                else
                {
                    do
                        *dst++ = value;
                    while (--count != 0);
                }
            }
            else
            {
                uint32_t count = code + 1;
                if (count >= kLongRun)
                {
                    std::memcpy(dst, src, count);
                    dst += count;
                    src += count;
                }
                else
                {
                    for (; count >= 4; count -= 4)
                    {
                        std::memcpy(dst, src, 4); // (one instruction)
                        dst += 4;
                        src += 4;
                    }
                    for (; count != 0; count--)
                        *dst++ = *src++;
                }
            }
        }
        return dst;
    }

    static MemoryStream DecodeChunkRLE(const void* src, size_t srcLength)
    {
        // Two passes: size the output exactly first, then decode with memset/memcpy into a single allocation.
        // The former one-byte-at-a-time WriteValue() loop with geometric buffer growth was the largest cost of
        // loading objects on slow CPUs (37 MB of sprite data for one RCT2 scenario).
        auto src8 = static_cast<const uint8_t*>(src);
        size_t outLength = 0;
        for (size_t i = 0; i < srcLength; i++)
        {
            uint8_t rleCodeByte = src8[i];
            if (rleCodeByte & 128)
            {
                i++;
                if (i >= srcLength)
                {
                    throw SawyerChunkException(kExceptionMessageCorruptRLE);
                }
                outLength += 257 - rleCodeByte;
            }
            else
            {
                const size_t len = rleCodeByte + 1;
                if (i + 1 >= srcLength || i + 1 + len > srcLength)
                {
                    throw SawyerChunkException(kExceptionMessageCorruptRLE);
                }
                outLength += len;
                i += len;
            }
            if (outLength > kMaxUncompressedChunkSize)
            {
                throw SawyerChunkException(kExceptionMessageDestinationTooSmall);
            }
        }

        if (outLength == 0)
        {
            return MemoryStream();
        }
        uint8_t* out = Memory::Allocate<uint8_t>(outLength);
        UnpackRLE(src8, src8 + srcLength, out); // (the first pass has checked every length)
        return MemoryStream(out, outLength, { MemoryAccess::read, MemoryAccess::write, MemoryAccess::owner });
    }

    static MemoryStream DecodeChunkRepeat(const void* src, size_t srcLength)
    {
        // Two passes, as for RLE: size the output, then write it straight into a single allocation.
        auto src8 = static_cast<const uint8_t*>(src);
        const uint8_t* const end = src8 + srcLength;
        size_t outLength = 0;
        for (auto p = src8; p < end; p++)
        {
            if (*p == 0xFF)
            {
                if (++p >= end)
                {
                    throw SawyerChunkException(kExceptionMessageCorruptRLE);
                }
                outLength++;
            }
            else
            {
                const size_t count = (*p & 7) + 1;
                const size_t back = 32 - (*p >> 3);
                // The bytes to repeat have to be there already.
                if (back > outLength || count > back)
                {
                    throw SawyerChunkException(kExceptionMessageCorruptRLE);
                }
                outLength += count;
            }
        }
        if (outLength == 0)
        {
            return MemoryStream();
        }

        uint8_t* const out = Memory::Allocate<uint8_t>(outLength);
        uint8_t* dst = out;
        for (auto p = src8; p < end;)
        {
            const uint32_t code = *p++;
            if (code == 0xFF)
            {
                *dst++ = *p++;
            }
            else
            {
                uint32_t count = (code & 7) + 1;
                const uint8_t* from = dst - (32 - (code >> 3));
                do
                    *dst++ = *from++;
                while (--count != 0);
            }
        }
        return MemoryStream(out, outLength, { MemoryAccess::read, MemoryAccess::write, MemoryAccess::owner });
    }

    static MemoryStream DecodeChunkRLERepeat(const void* src, size_t srcLength)
    {
        auto tempBuf = DecodeChunkRLE(src, srcLength);
        return DecodeChunkRepeat(tempBuf.GetData(), tempBuf.GetLength());
    }

    static MemoryStream DecodeChunkRotate(const void* src, size_t srcLength)
    {
        if (srcLength == 0)
        {
            return MemoryStream();
        }

        // Straight into one allocation instead of a stream call for every byte.
        auto src8 = static_cast<const uint8_t*>(src);
        uint8_t* const out = Memory::Allocate<uint8_t>(srcLength);
        uint8_t code = 1;
        for (size_t i = 0; i < srcLength; i++)
        {
            out[i] = Numerics::ror8(src8[i], code);
            code = (code + 2) % 8;
        }
        return MemoryStream(out, srcLength, { MemoryAccess::read, MemoryAccess::write, MemoryAccess::owner });
    }

    static MemoryStream DecodeChunk(const void* src, const ChunkHeader& header)
    {
        MemoryStream buf;

        switch (header.encoding)
        {
            case ChunkEncoding::none:
                buf.Write(src, header.length);
                break;
            case ChunkEncoding::rle:
                buf = DecodeChunkRLE(src, header.length);
                break;
            case ChunkEncoding::rleCompressed:
                buf = DecodeChunkRLERepeat(src, header.length);
                break;
            case ChunkEncoding::rotate:
                buf = DecodeChunkRotate(src, header.length);
                break;
            default:
                throw SawyerChunkException(kExceptionMessageInvalidChunkEncoding);
        }

        // Return the stream with the position at the beginning.
        buf.SetPosition(0);

        return buf;
    }
} // namespace OpenRCT2::SawyerCoding
