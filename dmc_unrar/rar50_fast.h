/* Omni360's own addition to dmc_unrar: a faster RAR 5.0 Huffman decoder, as
 * rar30_fast.h is for RAR 2.9/3.6. It uses that file's codes and its way of
 * reading the stream, so it's included after it.
 *
 * It decodes for as long as there's plenty of input in the bitstream's buffer,
 * into the window only, and copies the lot to the output once at the end: a
 * byte for every literal is then one write, not two. Block headers, filters,
 * a copy the output has no room for and anything odd are left to dmc_unrar's
 * own loop, with the state put back to before the symbol that asked for them.
 *
 * tools/test_rar checks it against dmc_unrar as it was.
 */

/** The most input a symbol takes is 10 bytes: 15 bits of code, 9 of length, 15
 *  of code, 25 of offset, 15 of code. DMC_UNRAR_FAST_MAX_INPUT has room for it
 *  and the load. */
#define DMC_UNRAR_FAST50_MAX_OFFSET_BITS 29

static void dmc_unrar_rar50_fast(dmc_unrar_rar50_context *ctx, uint8_t *buffer,
		dmc_unrar_size_t *buffer_offset, dmc_unrar_size_t buffer_size, dmc_unrar_size_t *running_output_count) {

	/* A length symbol's bits, and its length without them. */
	static const uint8_t LENGTH_BITS[DMC_UNRAR_50_LENGTH_CODE_COUNT] = {
		0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4,
		5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9
	};
	static const uint16_t LENGTH_BASES[DMC_UNRAR_50_LENGTH_CODE_COUNT] = {
		   2,    3,    4,    5,    6,    7,    8,    9,   10,   12,   14,   16,   18,   22,   26,
		  30,   34,   42,   50,   58,   66,   82,   98,  114,  130,  162,  194,  226,  258,  322,
		 386,  450,  514,  642,  770,  898, 1026, 1282, 1538, 1794, 2050, 2562, 3074, 3586
	};

	dmc_unrar_bs   *bs   = &ctx->ctx->bs;
	dmc_unrar_lzss *lzss = &ctx->ctx->lzss;

	const uint8_t  *in    = (const uint8_t *)bs->cache_l2;
	const uint16_t *table = ctx->huff_main.table;

	const uint32_t line_bits  = (uint32_t)DMC_UNRAR_BS_L1_SIZE_BITS(bs);
	const uint32_t left       = (uint32_t)DMC_UNRAR_BS_L1_BITS_REMAINING(bs);
	const uint32_t window_end = (uint32_t)lzss->window_size;
	const uint32_t mask       = (uint32_t)lzss->window_mask;

	uint8_t *window = lzss->window;
	uint8_t *to, *to_start, *to_end;
	uint32_t in_end = (uint32_t)(sizeof(bs->cache_l2) - DMC_UNRAR_FAST_MAX_INPUT) * 8;
	uint32_t at, at_start, window_at, seen;
	uint32_t old_offset[4], last_length;

	if (!buffer || bs->error || (bs->next_l2_line == 0))
		return;

	/* Where the stream is, as in dmc_unrar_rar30_fast(). */
	at = (uint32_t)bs->next_l2_line * line_bits - left;
	if ((left > 0) && (bs->cache != (dmc_unrar_bs_cache_t)(
	    dmc_unrar_bs_be2host_cache_line(bs->cache_l2[bs->next_l2_line - 1]) << bs->consumed_bits)))
		return;
	if (at >= in_end)
		return;
	at_start = at;

	/* A block ends where its header says, which a symbol may start short of
	 * but not at. */
	{
		const dmc_unrar_size_t here = ctx->ctx->current_input_start_bits + bs->offset_bits;

		if (here >= ctx->block_end_bits)
			return;
		if (ctx->block_end_bits - here < (dmc_unrar_size_t)(in_end - at))
			in_end = at + (uint32_t)(ctx->block_end_bits - here);
	}

	/* As far as the output has room, and the window before it wraps around. */
	window_at = (uint32_t)(lzss->window_offset & lzss->window_mask);
	to_start = to = window + window_at;
	to_end   = to + (size_t)DMC_UNRAR_MIN(buffer_size - *buffer_offset, (dmc_unrar_size_t)(window_end - window_at));

	/* How far back there's anything to copy, less what's decoded here. */
	seen = (lzss->window_offset > window_end) ? window_end : (uint32_t)lzss->window_offset;

	old_offset[0] = (uint32_t)ctx->old_offset[0];
	old_offset[1] = (uint32_t)ctx->old_offset[1];
	old_offset[2] = (uint32_t)ctx->old_offset[2];
	old_offset[3] = (uint32_t)ctx->old_offset[3];
	last_length   = (uint32_t)ctx->last_length;

	while ((to < to_end) && (at < in_end)) {
		const uint32_t symbol_at = at;
		uint32_t symbol, length, offset, found, repeat = 4;

		found = table[DMC_UNRAR_FAST_PEEK(DMC_UNRAR_FAST_TABLE_BITS)];
		if (!found) {
			found = dmc_unrar_fast_code_find(&ctx->huff_main, DMC_UNRAR_FAST_PEEK(16));
			if (!found)
				break;
		}

		at    += found & 0x0F;
		symbol = found >> 4;

		if (symbol < 256) {
			*to++ = (uint8_t)symbol;
			continue;
		}

		if (symbol >= 262) {
			uint32_t index = symbol - 262, bits;

			length = LENGTH_BASES[index];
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
			offset = index + 1;
			if (index >= 4) {
				bits = (index >> 1) - 1;
				if (bits > DMC_UNRAR_FAST50_MAX_OFFSET_BITS) {
					at = symbol_at;
					break;
				}

				offset = ((2 + (index & 1)) << bits) + 1;
				if (bits < 4) {
					offset += DMC_UNRAR_FAST_PEEK(bits);
					at     += bits;
				} else {
					if (bits > 4) {
						offset += DMC_UNRAR_FAST_PEEK(bits - 4) << 4;
						at     += bits - 4;
					}

					found = dmc_unrar_fast_code_find(&ctx->huff_small, DMC_UNRAR_FAST_PEEK(16));
					if (!found) {
						at = symbol_at;
						break;
					}
					at     += found & 0x0F;
					offset += found >> 4;
				}

				if (offset > 0x40000)
					length++;
				if (offset > 0x02000)
					length++;
				if (offset > 0x00100)
					length++;
			}

		} else if (symbol >= 258) {
			uint32_t index, bits;

			repeat = symbol - 258;
			offset = old_offset[repeat];

			found = dmc_unrar_fast_code_find(&ctx->huff_length, DMC_UNRAR_FAST_PEEK(16));
			if (!found) {
				at = symbol_at;
				break;
			}
			at += found & 0x0F;

			index  = found >> 4;
			length = LENGTH_BASES[index];
			if ((bits = LENGTH_BITS[index]) > 0) {
				length += DMC_UNRAR_FAST_PEEK(bits);
				at     += bits;
			}

		} else if ((symbol == 257) && (last_length > 0)) {
			repeat = 0;
			offset = old_offset[0];
			length = last_length;

		} else {
			/* A filter, or nothing to repeat. */
			at = symbol_at;
			break;
		}

		/* More than there's room for, or from before the start, which isn't a
		 * valid file. */
		if ((length > (uint32_t)(to_end - to)) || (offset == 0) || (offset > window_end) ||
		    (offset > seen + (uint32_t)(to - to_start))) {
			at = symbol_at;
			break;
		}

		/* The offset goes to the front, from where it was, or from nowhere. */
		if (repeat > 0) {
			if (repeat > 2)
				old_offset[3] = old_offset[2];
			if (repeat > 1)
				old_offset[2] = old_offset[1];
			old_offset[1] = old_offset[0];
			old_offset[0] = offset;
		}
		last_length = length;

		{
			uint32_t from_at = ((uint32_t)(to - window) - offset) & mask;

			if (from_at + length > window_end) {
				/* The copy itself wraps around. */
				while (length > 0) {
					*to++ = window[from_at++ & mask];
					length--;
				}
			} else {
				const uint8_t *from = window + from_at;

				if (offset >= 8) {
					while (length >= 8) {
						#ifdef _XBOX
						*(uint64_t *)to = *(const uint64_t *)from;
						#else
						memcpy(to, from, 8);
						#endif

						from += 8; to += 8;
						length -= 8;
					}
				} else if (offset == 1) {
					const uint8_t value = *from;

					while (length > 0) {
						*to++ = value;
						length--;
					}
				}

				while (length > 0) {
					*to++ = *from++;
					length--;
				}
			}
		}
	}

	/* Leave everything as dmc_unrar's own loop would have. */
	{
		const uint32_t produced = (uint32_t)(to - to_start);
		const uint32_t line = at / line_bits, used = at % line_bits;

		memcpy(buffer + *buffer_offset, to_start, produced);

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
	ctx->last_length   = last_length;
}
