#pragma once

#ifndef LYRA_ENGINE_UTILITIES_BINARY_H
#define LYRA_ENGINE_UTILITIES_BINARY_H

#include <cstring>
#include <type_traits>

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Sequential binary serializer writing into an owned byte buffer.
     */
    struct BinaryWriter
    {
        Vector<ubyte> buffer;

        /**
         * @brief Write a trivially copyable value in host byte order.
         */
        template <typename T>
        void write(const T& value)
        {
            static_assert(std::is_trivially_copyable_v<T>, "BinaryWriter::write requires a trivially copyable type");
            const auto* bytes = reinterpret_cast<const ubyte*>(&value);
            buffer.insert(buffer.end(), bytes, bytes + sizeof(T));
        }

        /**
         * @brief Append a raw byte range to the buffer.
         */
        void write_bytes(const void* data, usize size)
        {
            if (size == 0 || data == nullptr) return;
            const auto* bytes = reinterpret_cast<const ubyte*>(data);
            buffer.insert(buffer.end(), bytes, bytes + size);
        }

        /**
         * @brief Write a length-prefixed (uint) UTF-8 string.
         */
        void write_string(StringView str)
        {
            uint len = static_cast<uint>(str.size());
            write(len);
            write_bytes(str.data(), len);
        }
    };

    /**
     * @brief Bounds-checked sequential binary deserializer over a non-owning byte buffer.
     */
    struct BinaryReader
    {
        const ubyte* data = nullptr;
        usize        size = 0;
        usize        pos  = 0;

        /**
         * @brief Return the number of unread bytes remaining.
         */
        usize remaining() const
        {
            return pos < size ? size - pos : 0;
        }

        /**
         * @brief Return true if the cursor has reached or passed the end of the buffer.
         */
        bool eof() const
        {
            return pos >= size;
        }

        /**
         * @brief Read a trivially copyable value, advancing the cursor. Returns false on underflow.
         */
        template <typename T>
        bool read(T& out)
        {
            static_assert(std::is_trivially_copyable_v<T>, "BinaryReader::read requires a trivially copyable type");
            if (pos + sizeof(T) > size) return false;
            std::memcpy(&out, data + pos, sizeof(T));
            pos += sizeof(T);
            return true;
        }

        /**
         * @brief Read `count` raw bytes into `out`, advancing the cursor. Returns false on underflow.
         */
        bool read_bytes(void* out, usize count)
        {
            if (pos + count > size) return false;
            if (count > 0) {
                if (out == nullptr) return false;
                std::memcpy(out, data + pos, count);
                pos += count;
            }
            return true;
        }

        /**
         * @brief Read a length-prefixed (uint) string. Returns false on underflow.
         */
        bool read_string(String& out)
        {
            uint len = 0;
            if (!read(len)) return false;
            if (pos + len > size) return false;
            out.assign(reinterpret_cast<const char*>(data + pos), len);
            pos += len;
            return true;
        }
    };

} // namespace lyra

#endif // LYRA_ENGINE_UTILITIES_BINARY_H
