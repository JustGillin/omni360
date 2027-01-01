/* Omni360's own addition to dmc_unrar: a faster RAR 2.9/3.6 Huffman decoder.
 * Included by dmc_unrar.c, twice - once for the codes, once for the loop.
 *
 * dmc_unrar decodes a symbol at a time, through about ten small functions
 * that keep the bitstream's and the window's state in memory. A PC hides
 * that; the Xbox 360's processor stalls each time it reads back what it has
 * just written, and got through 2.6 MB of RAR a second (2026-12-30). Barely
 * compressed files - most of a game's - are nearly all literals, a symbol for
 * every byte.
 *
 * Here:
 *
 *   - A code is one table, built straight from its lengths, with the longer
 *     codes found by comparing. dmc_unrar's own are a tree and a table, four
 *     trees of 512 KB allocated and freed about every 20 KB of a RAR.
 *   - dmc_unrar_rar30_fast() decodes for as long as there's plenty of input
 *     in the bitstream's buffer and plenty of room in the output, with all of
 *     its state in locals. It leaves the ends of both, new code books,
 *     filters and anything wrong to dmc_unrar's own loop, having put the
 *     state back as if that had done the work.
 *
 * tools/test_rar checks it against dmc_unrar as it was.
 */

#ifndef DMC_UNRAR_FAST30_CODES
#define DMC_UNRAR_FAST30_CODES

/** The longest code. */
#define DMC_UNRAR_FAST_CODE_LENGTH 15
/** The most symbols in a code: RAR 5.0's main one; RAR 2.9/3.6's has 299. */
#define DMC_UNRAR_FAST_MAX_SYMBOLS 306
/** Codes up to this long are found in one look. */
#define DMC_UNRAR_FAST_TABLE_BITS  11

typedef struct dmc_unrar_fast_code_tag {
	/** By the next DMC_UNRAR_FAST_TABLE_BITS bits: symbol << 4 | length, or 0
	 *  for a longer code, or none. */
	uint16_t table[1 << DMC_UNRAR_FAST_TABLE_BITS];

	/** By length: codes up to this long are below this, as the top of 16 bits. */
	uint32_t limit[DMC_UNRAR_FAST_CODE_LENGTH + 1];
	/** By length: what to add to a code for its place in symbols[]. */
	int32_t base[DMC_UNRAR_FAST_CODE_LENGTH + 1];
	/** The symbols, in order of their codes. */
	uint16_t symbols[DMC_UNRAR_FAST_MAX_SYMBOLS];
} dmc_unrar_fast_code;

/** Make a code from its lengths, as dmc_unrar_huff_create_from_lengths() does. */
static dmc_unrar_return dmc_unrar_fast_code_create(dmc_unrar_fast_code *code,
		const uint8_t *lengths, dmc_unrar_size_t symbol_count) {

	uint32_t count[DMC_UNRAR_FAST_CODE_LENGTH + 1], place[DMC_UNRAR_FAST_CODE_LENGTH + 1];
	uint32_t next = 0, placed = 0, filled = 0, i, length;
	const uint32_t symbols = (uint32_t)symbol_count;

	DMC_UNRAR_ASSERT(code && lengths);
	DMC_UNRAR_ASSERT(symbol_count <= DMC_UNRAR_FAST_MAX_SYMBOLS);

	DMC_UNRAR_CLEAR_ARRAY(count);
	for (i = 0; i < symbols; i++)
		count[lengths[i] & 0x0F]++;

	code->limit[0] = 0;
	code->base[0]  = 0;
	for (length = 1; length <= DMC_UNRAR_FAST_CODE_LENGTH; length++) {
		next <<= 1;

		place[length]      = placed;
		code->base[length] = (int32_t)placed - (int32_t)next;

		next   += count[length];
		placed += count[length];

		/* More codes than there's room for. */
		if (next > (1u << length))
			return DMC_UNRAR_HUFF_PREFIX_PRESENT;

		code->limit[length] = next << (16 - length);
	}

	for (i = 0; i < symbols; i++)
		if (lengths[i] & 0x0F)
			code->symbols[place[lengths[i] & 0x0F]++] = (uint16_t)i;

	/* In order of their codes, each symbol's entries follow the last's. */
	placed = 0;
	for (length = 1; length <= DMC_UNRAR_FAST_TABLE_BITS; length++) {
		const uint32_t repeat = 1u << (DMC_UNRAR_FAST_TABLE_BITS - length);
		uint32_t n;

		for (n = count[length]; n > 0; n--) {
			const uint16_t entry = (uint16_t)((code->symbols[placed++] << 4) | length);

			for (i = 0; i < repeat; i++)
				code->table[filled++] = entry;
		}
	}
	while (filled < (1u << DMC_UNRAR_FAST_TABLE_BITS))
		code->table[filled++] = 0;

	return DMC_UNRAR_OK;
}

/** Find the symbol at the top of 16 bits: symbol << 4 | length, or 0 for none. */
static uint32_t dmc_unrar_fast_code_find(const dmc_unrar_fast_code *code, uint32_t bits16) {
	const uint32_t entry = code->table[bits16 >> (16 - DMC_UNRAR_FAST_TABLE_BITS)];
	uint32_t length;

	if (entry)
		return entry;

	for (length = DMC_UNRAR_FAST_TABLE_BITS + 1; length <= DMC_UNRAR_FAST_CODE_LENGTH; length++)
		if (bits16 < code->limit[length])
			return ((uint32_t)code->symbols[code->base[length] + (int32_t)(bits16 >> (16 - length))] << 4) | length;

	return 0;
}

/** Decode the next symbol, as dmc_unrar_huff_get_symbol() does. */
static uint32_t dmc_unrar_fast_code_get_symbol(const dmc_unrar_fast_code *code, dmc_unrar_bs *bs,
		dmc_unrar_return *err) {

	*err = DMC_UNRAR_OK;

	if (dmc_unrar_bs_has_at_least(bs, 16)) {
		const uint32_t found = dmc_unrar_fast_code_find(code, dmc_unrar_bs_peek_bits(bs, 16));

		if (dmc_unrar_bs_has_error(bs))
			*err = DMC_UNRAR_READ_FAIL;
		else if (!found)
			*err = DMC_UNRAR_HUFF_INVALID_CODE;

		if (*err != DMC_UNRAR_OK)
			return 0xFFFFFFFF;

		dmc_unrar_bs_skip_bits(bs, found & 0x0F);
		return found >> 4;
	}

	/* The last few bits. */
	{
		uint32_t value = 0, length;

		for (length = 1; length <= DMC_UNRAR_FAST_CODE_LENGTH; length++) {
			value = (value << 1) | dmc_unrar_bs_read_bits(bs, 1);
			if (dmc_unrar_bs_has_error(bs)) {
				*err = DMC_UNRAR_READ_FAIL;
				return 0xFFFFFFFF;
			}

			if ((value << (16 - length)) < code->limit[length])
				return code->symbols[code->base[length] + (int32_t)value];
		}
	}

	*err = DMC_UNRAR_HUFF_INVALID_CODE;
	return 0xFFFFFFFF;
}

#else /* DMC_UNRAR_FAST30_CODES */

/** The 32 bits of a big-endian stream from this byte on. The Xbox 360 is big-
 *  endian, and reads from any address. */
#ifdef _XBOX
	#define DMC_UNRAR_FAST_LOAD(p) (*(const uint32_t *)(p))
#else
	static uint32_t dmc_unrar_fast_load(const uint8_t *p) {
		return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
	}
	#define DMC_UNRAR_FAST_LOAD(p) dmc_unrar_fast_load(p)
#endif

/** The next n bits (1 to 25) of the stream. */
#define DMC_UNRAR_FAST_PEEK(n) ((DMC_UNRAR_FAST_LOAD(in + (at >> 3)) << (at & 7)) >> (32 - (n)))

/** The longest copy: 224 + 31 + 3, and 1 for each of two far distances. */
#define DMC_UNRAR_FAST_MAX_COPY 260
/** The most input a symbol takes is 8 bytes: 15 bits of code, 5 of length, 15
 *  of code, 14 of offset, 15 of code. Loads reach 4 bytes further. */
#define DMC_UNRAR_FAST_MAX_INPUT 16

static void dmc_unrar_rar30_fast(dmc_unrar_rar30_context *ctx, uint8_t *buffer,
		dmc_unrar_size_t *buffer_offset, dmc_unrar_size_t buffer_size, dmc_unrar_size_t *running_output_count) {

	static const uint8_t LENGTH_BASES[28] = {
		  0,   1,   2,   3,   4,   5,   6,   7,   8,  10,  12,  14,  16,  20,
		 24,  28,  32,  40,  48,  56,  64,  80,  96, 112, 128, 160, 192, 224
	};
	static const uint8_t LENGTH_BITS[28] = {
		  0,   0,   0,   0,   0,   0,   0,   0,   1,   1,   1,   1,   2,   2,
		  2,   2,   3,   3,   3,   3,   4,   4,   4,   4,   5,   5,   5,   5
	};
	static const uint32_t OFFSET_BASES[60] = {
		      0,       1,       2,       3,       4,       6,       8,      12,      16,      24,
		     32,      48,      64,      96,     128,     192,     256,     384,     512,     768,
		   1024,    1536,    2048,    3072,    4096,    6144,    8192,   12288,   16384,   24576,
		  32768,   49152,   65536,   98304,  131072,  196608,  262144,  327680,  393216,  458752,
		 524288,  589824,  655360,  720896,  786432,  851968,  917504,  983040, 1048576, 1310720,
		1572864, 1835008, 2097152, 2359296, 2621440, 2883584, 3145728, 3407872, 3670016, 3932160
	};
	static const uint8_t OFFSET_BITS[60] = {
		      0,       0,       0,       0,       1,       1,       2,       2,       3,       3,
		      4,       4,       5,       5,       6,       6,       7,       7,       8,       8,
		      9,       9,      10,      10,      11,      11,      12,      12,      13,      13,
		     14,      14,      15,      15,      16,      16,      16,      16,      16,      16,
		     16,      16,      16,      16,      16,      16,      16,      16,      18,      18,
		     18,      18,      18,      18,      18,      18,      18,      18,      18,      18
	};
	static const uint8_t SHORT_BASES[8] = { 0, 4, 8, 16, 32, 64, 128, 192 };
	static const uint8_t SHORT_BITS[8]  = { 2, 2, 3,  4,  5,  6,   6,   6 };

	dmc_unrar_bs   *bs   = &ctx->ctx->bs;
	dmc_unrar_lzss *lzss = &ctx->ctx->lzss;

	const uint8_t  *in    = (const uint8_t *)bs->cache_l2;
	const uint16_t *table = ctx->huff_main.table;

	const uint32_t line_bits  = (uint32_t)DMC_UNRAR_BS_L1_SIZE_BITS(bs);
	const uint32_t left       = (uint32_t)DMC_UNRAR_BS_L1_BITS_REMAINING(bs);
	const uint32_t in_end     = (uint32_t)(sizeof(bs->cache_l2) - DMC_UNRAR_FAST_MAX_INPUT) * 8;
	const uint32_t window_end = (uint32_t)lzss->window_size;
	const uint32_t mask       = (uint32_t)lzss->window_mask;

	uint8_t *out, *out_start, *out_end;
	uint8_t *window = lzss->window;
	uint32_t at, at_start, window_at, seen;

	uint32_t old_offset[4], last_offset, last_length, last_small, small_repeat;

	if (!buffer || bs->error || (bs->next_l2_line == 0))
		return;

	/* Where the stream is, in the bits of cache_l2. What's left in the L1
	 * cache has to be the end of the line before next_l2_line; it isn't when
	 * the buffer has been filled again since. */
	at = (uint32_t)bs->next_l2_line * line_bits - left;
	if ((left > 0) && (bs->cache != (dmc_unrar_bs_cache_t)(
	    dmc_unrar_bs_be2host_cache_line(bs->cache_l2[bs->next_l2_line - 1]) << bs->consumed_bits)))
		return;
	at_start = at;

	/* As far as the output, and the window before it wraps around, have room
	 * for the longest copy. */
	window_at = (uint32_t)(lzss->window_offset & lzss->window_mask);
	{
		const dmc_unrar_size_t room = DMC_UNRAR_MIN(buffer_size - *buffer_offset,
		                                            (dmc_unrar_size_t)(window_end - window_at));
		if ((room <= DMC_UNRAR_FAST_MAX_COPY) || (at >= in_end))
			return;

		out_start = out = buffer + *buffer_offset;
		out_end   = out + (size_t)(room - DMC_UNRAR_FAST_MAX_COPY);
	}

	/* How far back there's anything to copy, less what's decoded here. */
	seen = (lzss->window_offset > window_end) ? window_end : (uint32_t)lzss->window_offset;

	old_offset[0] = (uint32_t)ctx->old_offset[0];
	old_offset[1] = (uint32_t)ctx->old_offset[1];
	old_offset[2] = (uint32_t)ctx->old_offset[2];
	old_offset[3] = (uint32_t)ctx->old_offset[3];
	last_offset   = (uint32_t)ctx->last_offset;
	last_length   = (uint32_t)ctx->last_length;
	last_small    = (uint32_t)ctx->last_small;
	small_repeat  = (uint32_t)ctx->small_offset_repeat_count;

	/* window[window_at] follows out: the distance between them never changes. */
	window += window_at;
	#define DMC_UNRAR_FAST_WINDOW (window + (out - out_start))

	while ((out < out_end) && (at < in_end)) {
		const uint32_t symbol_at = at;
		uint32_t symbol, length, offset, found;

		found = table[DMC_UNRAR_FAST_PEEK(DMC_UNRAR_FAST_TABLE_BITS)];
		if (!found) {
			found = dmc_unrar_fast_code_find(&ctx->huff_main, DMC_UNRAR_FAST_PEEK(16));
			if (!found)
				break;
		}

		at    += found & 0x0F;
		symbol = found >> 4;

		if (symbol < 256) {
			*DMC_UNRAR_FAST_WINDOW = (uint8_t)symbol;
			*out++ = (uint8_t)symbol;
			continue;
		}

		if (symbol >= 271) {
			uint32_t index = symbol - 271, bits;

			length = LENGTH_BASES[index] + 3;
			if ((bits = LENGTH_BITS[index]) > 0) {
				length += DMC_UNRAR_FAST_PEEK(bits);
				at     += bits;
			}

			found = dmc_unrar_fast_code_find(&ctx->huff_offset, DMC_UNRAR_FAST_PEEK(16));
			if (!found) {
				at = symbol_at;
				break;
			}
			at += found & 0x0F;

			index  = found >> 4;
			offset = OFFSET_BASES[index] + 1;

			if ((bits = OFFSET_BITS[index]) > 0) {
				if (index > 9) {
					if (bits > 4) {
						offset += DMC_UNRAR_FAST_PEEK(bits - 4) << 4;
						at     += bits - 4;
					}

					if (small_repeat > 0) {
						small_repeat--;
						offset += last_small;
					} else {
						found = dmc_unrar_fast_code_find(&ctx->huff_small, DMC_UNRAR_FAST_PEEK(16));
						if (!found) {
							at = symbol_at;
							break;
						}
						at += found & 0x0F;

						if ((found >> 4) == 16)
							small_repeat = 15;
						else
							last_small = found >> 4;

						offset += last_small;
					}
				} else {
					offset += DMC_UNRAR_FAST_PEEK(bits);
					at     += bits;
				}
			}

			if (offset >= 0x40000)
				length++;
			if (offset >= 0x2000)
				length++;

			old_offset[3] = old_offset[2];
			old_offset[2] = old_offset[1];
			old_offset[1] = old_offset[0];
			old_offset[0] = offset;

		} else if (symbol >= 263) {
			const uint32_t index = symbol - 263;

			length = 2;
			offset = SHORT_BASES[index] + 1 + DMC_UNRAR_FAST_PEEK(SHORT_BITS[index]);
			at    += SHORT_BITS[index];

			old_offset[3] = old_offset[2];
			old_offset[2] = old_offset[1];
			old_offset[1] = old_offset[0];
			old_offset[0] = offset;

		} else if (symbol >= 259) {
			uint32_t index, bits, i;

			found = dmc_unrar_fast_code_find(&ctx->huff_length, DMC_UNRAR_FAST_PEEK(16));
			if (!found) {
				at = symbol_at;
				break;
			}
			at += found & 0x0F;

			index  = found >> 4;
			length = LENGTH_BASES[index] + 2;
			if ((bits = LENGTH_BITS[index]) > 0) {
				length += DMC_UNRAR_FAST_PEEK(bits);
				at     += bits;
			}

			index  = symbol - 259;
			offset = old_offset[index];
			for (i = index; i > 0; i--)
				old_offset[i] = old_offset[i - 1];
			old_offset[0] = offset;

		} else if ((symbol == 258) && (last_length > 0)) {
			offset = last_offset;
			length = last_length;

		} else {
			/* A new code book, a filter, or nothing to repeat. */
			at = symbol_at;
			break;
		}

		last_offset = offset;
		last_length = length;

		{
			const uint32_t produced = (uint32_t)(out - out_start);
			uint8_t *to = DMC_UNRAR_FAST_WINDOW;
			const uint32_t from_at = (window_at + produced - offset) & mask;

			if (offset > seen + produced) {
				/* From before the start: not a valid file. */
				lzss->error = true;
				break;
			}

			if (from_at + length > window_end) {
				/* The copy itself wraps around. */
				uint32_t from = from_at;
				uint32_t n;

				for (n = 0; n < length; n++) {
					const uint8_t value = lzss->window[from++ & mask];

					*to++  = value;
					*out++ = value;
				}
				continue;
			}

			{
				const uint8_t *from = lzss->window + from_at;

				if (offset >= 4) {
					while (length >= 4) {
						uint32_t value;

						#ifdef _XBOX
						value = *(const uint32_t *)from;
						*(uint32_t *)to  = value;
						*(uint32_t *)out = value;
						#else
						memcpy(&value, from, 4);
						memcpy(to, &value, 4);
						memcpy(out, &value, 4);
						#endif

						from += 4; to += 4; out += 4;
						length -= 4;
					}
				} else if (offset == 1) {
					const uint8_t value = *from;

					while (length > 0) {
						*to++  = value;
						*out++ = value;
						length--;
					}
				}

				while (length > 0) {
					const uint8_t value = *from++;

					*to++  = value;
					*out++ = value;
					length--;
				}
			}
		}
	}

	#undef DMC_UNRAR_FAST_WINDOW

	/* Leave everything as dmc_unrar's own loop would have. */
	{
		const uint32_t produced = (uint32_t)(out - out_start);
		const uint32_t line = at / line_bits, used = at % line_bits;

		bs->cache         = dmc_unrar_bs_be2host_cache_line(bs->cache_l2[line]) << used;
		bs->consumed_bits = used;
		bs->next_l2_line  = line + 1;
		bs->offset_bits  += at - at_start;

		lzss->window_offset += produced;
		*buffer_offset      += produced;
		if (running_output_count)
			*running_output_count += produced;
	}

	ctx->old_offset[0] = old_offset[0];
	ctx->old_offset[1] = old_offset[1];
	ctx->old_offset[2] = old_offset[2];
	ctx->old_offset[3] = old_offset[3];
	ctx->last_offset   = last_offset;
	ctx->last_length   = last_length;
	ctx->last_small    = last_small;
	ctx->small_offset_repeat_count = small_repeat;
}

#endif /* DMC_UNRAR_FAST30_CODES */
