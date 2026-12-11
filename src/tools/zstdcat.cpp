// zstdcat — decompress a .zstd frame to stdout.
//
// Why this exists: the fuel corpus (C:\Projects\memory\recovered\memory-corpora,
// 485 files / 642.5 MiB of .v4.jsonl.zstd) has to be READ by the gold-gate rig and by the
// D2 encrypt-then-destroy pass, and X1 had no way to decode it: no zstd.exe on PATH, and no
// zstandard module in Python (both measured). The decoder was never the missing part -
// third_party/zstd/lib is vendored here and its objects already link into every binary in
// this repo (the Makefile names them: ZSTD_DIR = third_party/zstd/lib, the object list
// ZSTD_DEPS at Makefile:47-54, reached with $(ZSTD_INC)/$(ZSTD_DEFS)) - what was missing
// was an entry point that exposes it. One small TU, no new dependency. (The old note cited
// build-x1/zstd-decompress.obj; that build root was deleted by the operator, so the source
// of the objects is named instead of a path that no longer exists.)
//
// Streaming, not ZSTD_decompress with a content size: the corpus was written by a streaming
// encoder, so a frame may not carry a content size and a single-shot call would fail on
// exactly the files we need to read.
//
// Exit codes — the law stated here (before, nothing in this file promised any):
//   2  bad arguments (argc != 2)
//   1  input cannot be opened, a READ error, a SHORT WRITE to stdout, a zstd decode
//      error, or input with NO COMPLETE FRAME (truncated, or no frame at all: is a decode
//      failure, not a success)
//   0  a complete frame (or frames) decoded and written
// The frame-completion rule is zstd's own contract, third_party/zstd/lib/zstd.h:938-940:
//   "@return : 0 when a frame is completely decoded and fully flushed,
//    or an error code, which can be tested using ZSTD_isError(),
//    or any other value > 0, which means there is some decoding or flushing to do
//    to complete current frame."
// So a non-zero, non-error return means "not finished"; the tool must not exit 0 on it.

#include <cstdio>
#include <vector>

#ifdef _WIN32
#include <fcntl.h> // _O_BINARY
#include <io.h>    // _fileno, _setmode
#endif

#include "zstd.h"

// Short-write law (the exit-1 class above): a partial std::fwrite is an IO failure,
// never a silent truncation of the decoded stream. Returns false when fewer bytes
// than asked for were written.
static bool write_all(std::FILE* out, const char* data, std::size_t n) {
  std::size_t off = 0;
  while (off < n) {
    const std::size_t want = n - off;
    const std::size_t put = std::fwrite(data + off, 1, want, out);
    if (put == 0 || put > want)
      return false;
    off += put;
  }
  return true;
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: zstdcat <file.zstd>\n");
    return 2;
  }
#ifdef _WIN32
  // Windows opens stdout in TEXT mode by default: every \n written becomes \r\n, silently
  // corrupting the decoded byte stream when stdout is redirected (`zstdcat f.zstd > out`).
  // Force binary so stdout is byte-faithful. No-op on POSIX, where stdout is always binary.
  // (Found 2026-12-05: this is why a Windows-captured decode of a corpus file differed from
  // the in-memory decode by exactly one \r per line.)
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  std::FILE* in = std::fopen(argv[1], "rb");
  if (!in) {
    std::fprintf(stderr, "cannot open %s\n", argv[1]);
    return 1;
  }

  ZSTD_DStream* ds = ZSTD_createDStream();
  if (!ds) {
    std::fclose(in);
    std::fprintf(stderr, "ZSTD_createDStream failed\n");
    return 1;
  }
  size_t rc = ZSTD_initDStream(ds);
  if (ZSTD_isError(rc)) {
    std::fprintf(stderr, "init: %s\n", ZSTD_getErrorName(rc));
    ZSTD_freeDStream(ds);
    std::fclose(in);
    return 1;
  }

  std::vector<char> inBuf(ZSTD_DStreamInSize());
  std::vector<char> outBuf(ZSTD_DStreamOutSize());
  for (;;) {
    size_t got = std::fread(inBuf.data(), 1, inBuf.size(), in);
    ZSTD_inBuffer ib{inBuf.data(), got, 0};
    do {
      ZSTD_outBuffer ob{outBuf.data(), outBuf.size(), 0};
      rc = ZSTD_decompressStream(ds, &ob, &ib);
      if (ZSTD_isError(rc)) {
        std::fprintf(stderr, "decompress: %s\n", ZSTD_getErrorName(rc));
        ZSTD_freeDStream(ds);
        std::fclose(in);
        return 1;
      }
      if (!write_all(stdout, outBuf.data(), ob.pos)) { // short-write law -> exit 1
        std::fprintf(stderr, "stdout write refused (short write)\n");
        ZSTD_freeDStream(ds);
        std::fclose(in);
        return 1;
      }
    } while (ib.pos < ib.size);
    if (got < inBuf.size())
      break; // short read means end-of-input; a READ error is checked below
  }
  if (std::ferror(in)) { // exit-1 IO class: a read error is NOT end-of-input (exit 0 was a lie)
    std::fprintf(stderr, "read error on %s\n", argv[1]);
    ZSTD_freeDStream(ds);
    std::fclose(in);
    return 1;
  }

  // Frame-completion law (zstd.h:938-940, quoted in the header above): rc > 0 and
  // not an error means "some decoding or flushing to do to complete current frame",
  // so this is the exit-1 class until proven otherwise. With no input left, keep
  // asking the decoder to flush; a state that returns the same > 0 hint while
  // producing no output can never complete, so the input ended inside a frame.
  while (rc > 0) {
    ZSTD_inBuffer none{inBuf.data(), 0, 0};
    ZSTD_outBuffer ob{outBuf.data(), outBuf.size(), 0};
    rc = ZSTD_decompressStream(ds, &ob, &none);
    if (ZSTD_isError(rc)) {
      std::fprintf(stderr, "decompress: %s\n", ZSTD_getErrorName(rc));
      ZSTD_freeDStream(ds);
      std::fclose(in);
      return 1;
    }
    if (!write_all(stdout, outBuf.data(), ob.pos)) { // short-write law -> exit 1
      std::fprintf(stderr, "stdout write refused (short write)\n");
      ZSTD_freeDStream(ds);
      std::fclose(in);
      return 1;
    }
    if (ob.pos == 0)
      break; // no output with no input: the frame cannot be completed (rc != 0 -> exit 1)
  }
  if (rc != 0) { // exit-1 class: no complete frame decoded (truncated stream, or no frame at all)
    std::fprintf(stderr, "no complete frame in the input (truncated, or no frame at all): not a "
                         "successful decode\n");
    ZSTD_freeDStream(ds);
    std::fclose(in);
    return 1;
  }
  std::fflush(stdout);
  ZSTD_freeDStream(ds);
  std::fclose(in);
  return 0;
}
