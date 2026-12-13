// safetensors2gguf.cpp — the tool's main(): two args, read, convert, write.
// Named-TU rule: src/tools/ is outside both wildcards, so nothing links this
// TU into fleet-test; the suite pins the logic through the header (the
// sessioncat precedent). Built by the root Makefile's safetensors2gguf target.
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "tools/safetensors2gguf.hpp"

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr,
                 "usage: %s <in.safetensors> <out.gguf>\n"
                 "the bridge from safetensors-shaped weights to the GGUF the "
                 "engine reads; F32 and F16 pass through, BF16 widens, anything "
                 "else is refused by name\n",
                 argv[0]);
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  if (!in) {
    std::fprintf(stderr, "cannot open %s\n", argv[1]);
    return 1;
  }
  std::vector<char> blob((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();
  const fleet::st2gg::convert_result r = fleet::st2gg::read_safetensors(blob);
  if (!r.ok) {
    std::fprintf(stderr, "refused: %s\n", r.message.c_str());
    return 1;
  }
  std::string message;
  if (!fleet::st2gg::write_gguf(r.tensors, argv[2], message)) {
    std::fprintf(stderr, "refused: %s\n", message.c_str());
    return 1;
  }
  std::printf("converted %zu tensors from %s to %s\n", r.tensors.size(), argv[1], argv[2]);
  return 0;
}