# HTTP Downloads

`downloadFile.cpp` is responsible for transferring HTTP response bodies after a TLS connection is established.

## Entry Points

`downloadFile.h` declares three ways in:

- `httpRequestHTTPS()` is the general one: GET or POST with a body, extra header lines (`Range`, `Cookie`, `Authorization`), `Set-Cookie` capture, a `progressFn` callback that can also cancel, a known total size for responses without `Content-Length`, and `appendToFile` for resuming a file with a `Range` request (only a 206 is accepted then, since a 200 would be the whole file again).
- `downloadFileHTTPS()` is a GET-only wrapper around it, kept from X-Store.
- `HttpsSession` (`HttpsSessionOpen`, `HttpsSessionGet`, `HttpsSessionClose`) keeps one keep-alive connection per host for runs of small buffer-mode GETs, such as the dozens of `Range` requests that walk a RAR's headers. TLS setup is the slow part on the 360, so reusing the connection saves most of the time. A reused connection that the server closed while idle is retried once on a fresh one. Responses are read by `ReadHttpResponse()` (`HttpResponse.cpp`), which finds the end of a response from the response itself rather than waiting for the connection to close.

Large downloads to a file go through `httpRequestHTTPS()`, which hands the writing to a `FileWriter` thread so the receiving thread never waits for the drive.

`downloadFileHTTPS()` takes:

- `URL`: full HTTPS URL.
- `fileName`: output path when writing to disk.
- `dataBuffer`: either the memory output buffer or a redirect URL output buffer, depending on mode.
- `outputBufferSize`: input capacity and output length for memory/redirect buffers.
- `downloadIntoFile`: `true` streams body to disk; `false` stores body in memory.
- `printFunction`: logging/progress callback, normally `dprintf`.

Return value is an HTTP status code when available. A status of `-1` means a 200 response started but later failed during transfer/write/validation.

## Response Reader

`DumpResponse()` reads decrypted bytes from `XboxTLS_Read()` and handles:

- header buffering,
- HTTP status parsing,
- `Content-Length`,
- `Location` redirects,
- `Transfer-Encoding: chunked`,
- file output,
- memory output,
- split archive output,
- progress reporting,
- final size validation.

It allocates:

- a 4 MB network buffer,
- a 4 MB file buffer for `setvbuf()`,
- a 16 KB header buffer on the stack.

## Header End Detection

`FindHeaderEnd()` in `parsing.cpp` recognizes both:

- CRLF headers ending in `\r\n\r\n`,
- LF-only headers ending in `\n\n`.

`DumpResponse()` copies received bytes into `headerBuffer` until that marker is found. The bytes after the marker are treated as the first body bytes.

If headers exceed 16 KB, the download fails.

## Status And Headers

`parseStatus()` finds the first space in the status line and converts the following digits to an integer.

`parseContentLength()` searches for `Content-Length: ` and converts the following number to `unsigned long long`.

`HeaderContainsToken()` scans header lines case-insensitively for a named header containing a token. `DumpResponse()` uses it to detect:

```text
Transfer-Encoding: chunked
```

The header token parser is case-insensitive but not a full RFC parser; it is tailored to the headers this app needs.

## Redirects

For status `302`, `DumpResponse()` extracts `Location: ` with `parseLocation()`.

Depending on caller mode, it writes the redirect URL to:

- `redirectBuffer`, if provided,
- otherwise `outputBuffer`, when in memory mode,
- otherwise `file`, if file mode supplied an open file.

It then returns `302` as a successful redirect discovery rather than a failed transfer.

File-mode requests do **not** follow redirects themselves: the caller resolves a 302 through buffer mode first, then downloads from the URL it got.

## Non-200 Status Handling

For non-200 status codes, `DumpResponse()` logs the status. Special handling:

- `429`: logs that the request was rate-limited.
- `404`: logs page not found.
- `302`: handled as redirect as described above.

Other non-200 statuses fail the download.

## Memory Mode

When `outputBuffer` is non-null, `DumpResponse()` writes response body bytes into memory instead of a file.

`outputBufferPointer` is a global offset reset at the start of each response. `WriteBody()` copies bytes into `outputBuffer + outputBufferPointer` and increments the offset.

Before copying a read block, `DumpResponse()` checks that `totalWritten + r` fits inside the original buffer capacity. After success:

- `*outputBufferSize` becomes the total body bytes written,
- `outputBuffer[totalWritten]` is set to `'\0'`.

This is why HTML/JSON callers can parse the response as a C string.

## File Mode

When memory mode is not used, `DumpResponse()` opens `fileName` in binary write mode and applies the 4 MB file buffer with `setvbuf()`.

The first body bytes that arrived with the headers are written before the function enters the longer read loop.

## Split Download Files

If `fileName` ends in `.001`, file mode enables split output. X-Store used this for its downloaded 7z archives; nothing in Omni360 asks for a `.001` file now, so it is unused but kept.

The split threshold is:

```text
0xF0000000
```

This is below the practical 4 GB FATX/FAT32 limit, leaving margin instead of writing exactly to the maximum.

When a read would overflow the current part:

1. Write only enough bytes to fill the current part.
2. Close it.
3. Increment the numeric suffix with `IncrementSplitFilename()`.
4. Open the next part.
5. Write the remaining bytes from the same read block to the new part.

`IncrementSplitFilename()` walks the trailing digits and increments them with carry. It turns `.001` into `.002`, `.009` into `.010`, etc. If there are no trailing digits or all digits overflow to zero, it fails.

## Chunked Transfer Decoding

`ChunkedDecodeState` has three active states:

- `0`: reading the chunk size line,
- `1`: writing chunk data,
- `2`: consuming the CRLF after chunk data,
- `3`: terminal state after a zero-size chunk.

`ParseChunkSize()` reads a hex number and stops at chunk extensions or whitespace.

`WriteChunkedBody()` feeds decoded body bytes through `WriteBody()`.

Chunked downloads are supported for memory/file output in general, but chunked split-file downloads are explicitly rejected after header processing:

```text
ERROR: chunked split file not supported yet
```

Every request asks for identity encoding, so large downloads are expected to come with a `Content-Length`, not chunked.

## Progress Reporting

`DumpResponse()` reports rough speed early, then for non-chunked file downloads reports:

- KB downloaded,
- total KB from `Content-Length`,
- recent speed,
- average speed,
- elapsed time,
- remaining time.

The code guards against divide-by-zero cases by falling back to a simpler progress line.

## Completion Validation

At the end, if `Content-Length` was present and `totalWritten != totalContentLength`, the download is considered likely failed.

For a response that initially had status 200, the failure return code becomes `-1`.

If no `Content-Length` is present, the size mismatch check is skipped.
