module Sort;

/**
 * @brief Convert an IEEE-754 float into a radix-sortable unsigned 32-bit integer
 *        preserving ascending numerical order across negative and positive values.
 */
public uint float_to_sortable_uint(float value)
{
    uint bits = asuint(value);
    uint mask = uint(int(bits) >> 31) | 0x80000000u;
    return bits ^ mask;
}

/**
 * @brief Inverse of float_to_sortable_uint().
 */
public float sortable_uint_to_float(uint key)
{
    uint mask = ((key >> 31) != 0u) ? 0x80000000u : 0xFFFFFFFFu;
    return asfloat(key ^ mask);
}

/**
 * @brief Convert an IEEE-754 float into a radix-sortable unsigned 32-bit integer
 *        preserving descending numerical order (e.g., back-to-front depth sorting).
 */
public uint float_to_sortable_uint_desc(float value)
{
    return ~float_to_sortable_uint(value);
}

/**
 * @brief Inverse of float_to_sortable_uint_desc().
 */
public float sortable_uint_desc_to_float(uint key)
{
    return sortable_uint_to_float(~key);
}
