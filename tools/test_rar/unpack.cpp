/* Unpacks every file in a RAR held in memory, and prints what came out: one
 * line per file with its result, size and checksum, or how fast it went.
 * run_test.py builds it twice, over dmc_unrar as it is here and as it was.
 *
 *   unpack file.rar [chunk size] [damage seed] [-t]
 */
/* As src/RarUnpack.cpp has it. */
#define DMC_UNRAR_DISABLE_STDIO 1
#define DMC_UNRAR_DISABLE_WIN32 1
#define DMC_UNRAR_DISABLE_BE32TOH_BE64TOH 1
#define DMC_HAS_LARGE_FILE_SUPPORT 1
#define DMC_UNRAR_MAX_DICT_SIZE (64u * 1024u * 1024u)
#define DMC_UNRAR_MAX_COMPRESSION_RATIO (40000u) // more than src/RarUnpack.cpp's: run_test.py packs blank files
#define DMC_UNRAR_BS_BUFFER_SIZE (16 * 1024)
#include DMC_UNRAR_SOURCE

#include <stdio.h>
#include <time.h>

typedef struct { unsigned long long size, hash; } Sum;

static bool Take(void *opaque, void **buffer, dmc_unrar_size_t *bufferSize, dmc_unrar_size_t size, dmc_unrar_return *err) {
	Sum *sum = (Sum *)opaque;
	const unsigned char *p = (const unsigned char *)*buffer;
	dmc_unrar_size_t i;
	(void)bufferSize; (void)err;
	for (i = 0; i < size; i++)
		sum->hash = (sum->hash ^ p[i]) * 1099511628211ULL;
	sum->size += size;
	return true;
}

static bool Count(void *opaque, void **buffer, dmc_unrar_size_t *bufferSize, dmc_unrar_size_t size, dmc_unrar_return *err) {
	(void)buffer; (void)bufferSize; (void)err;
	((Sum *)opaque)->size += size;
	return true;
}

int main(int argc, char **argv) {
	const size_t chunkSize = argc > 2 ? (size_t)atol(argv[2]) : 4 * 1024 * 1024;
	const unsigned seed = argc > 3 ? (unsigned)atol(argv[3]) : 0;
	const bool timed = argc > 4;
	FILE *f = fopen(argv[1], "rb");
	unsigned char *rar;
	void *chunk = malloc(chunkSize);
	long size;
	dmc_unrar_archive archive;
	dmc_unrar_return r;
	dmc_unrar_size_t i;
	Sum all = { 0, 0 };
	clock_t start;

	fseek(f, 0, SEEK_END); size = ftell(f); rewind(f);
	rar = (unsigned char *)malloc(size);
	if (fread(rar, 1, size, f) != (size_t)size) return 2;
	fclose(f);

	/* Past the headers, mostly: each is a RAR of one file. */
	if (seed) {
		unsigned x = seed * 2654435761u;
		int n;
		for (n = 0; n < 1 + (int)(seed % 4); n++) {
			x = x * 1664525u + 1013904223u;
			const long among = (seed % 3) ? size : size / 40;
			const long from = size > 1000 ? 200 : size / 2;
			rar[from + (x >> 4) % (among > 2 * from ? among - 2 * from : size / 4)] ^= (unsigned char)(1 + (x >> 24) % 255);
		}
	}

	dmc_unrar_archive_init(&archive);
	r = dmc_unrar_archive_open_mem(&archive, rar, size);
	if (r != DMC_UNRAR_OK) { printf("can't open: %s\n", dmc_unrar_strerror(r)); return 1; }

	start = clock();
	for (i = 0; i < dmc_unrar_get_file_count(&archive); i++) {
		Sum sum = { 0, 14695981039346656037ULL };
		r = dmc_unrar_extract_file_with_callback(&archive, i, chunk, chunkSize, NULL, true, timed ? &all : &sum, timed ? Count : Take);
		if (!timed) printf("%s %llu %016llx\n", r == DMC_UNRAR_OK ? "OK" : "bad", sum.size, sum.hash);
	}
	if (timed) printf("%.1f MB/s of the RAR\n", size / 1e6 / ((double)(clock() - start) / CLOCKS_PER_SEC));
	dmc_unrar_archive_close(&archive);
	free(chunk);
	free(rar);
	return 0;
}
