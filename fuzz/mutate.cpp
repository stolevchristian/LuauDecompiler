// Mutation fuzzer for the bytecode parser, disassembler and decompiler.
//
//   luaudec-fuzz [-n iterations] [-s seed] [-o crash.luauc] corpus.luauc...
//
// Each iteration picks a corpus file, applies a few random mutations (byte flips, byte sets,
// interesting values, chunk copies, truncation) and runs parse + disassemble + decompile on it.
// Malformed input must be rejected with an exception; anything else (a crash, an assertion, a hang)
// is a bug. Before every iteration the input is written to the -o file, so after a crash or a hang
// that file holds the input that caused it. Also builds as a libFuzzer target with
// -DLUAUDEC_LIBFUZZER (LLVMFuzzerTestOneInput).
#include "bytecode/Bytecode.h"
#include "disasm/Disasm.h"
#include "lift/Lift.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace luaudec;

static void runOne(const uint8_t* data, size_t size)
{
    try
    {
        Module m = parseBytecode(data, size);
        disassemble(m);
        LiftOptions options;
        decompile(m, options);
    }
    catch (const std::exception&)
    {
        // rejecting malformed input is the expected outcome
    }
}

#ifdef LUAUDEC_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    runOne(data, size);
    return 0;
}
#else

static std::vector<uint8_t> readFile(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void mutate(std::vector<uint8_t>& buf, std::mt19937& rng)
{
    static const uint8_t interesting[] = {0, 1, 2, 0x7f, 0x80, 0xff, 0xfe, 0x40, 0x10};
    int count = 1 + int(rng() % 4);
    for (int i = 0; i < count && !buf.empty(); ++i)
    {
        size_t pos = rng() % buf.size();
        switch (rng() % 6)
        {
        case 0:
            buf[pos] ^= uint8_t(1u << (rng() % 8));
            break;
        case 1:
            buf[pos] = uint8_t(rng());
            break;
        case 2:
            buf[pos] = interesting[rng() % sizeof(interesting)];
            break;
        case 3:
        {
            // copy a chunk from elsewhere in the input
            size_t from = rng() % buf.size();
            size_t len = 1 + rng() % 16;
            for (size_t k = 0; k < len && pos + k < buf.size() && from + k < buf.size(); ++k)
                buf[pos + k] = buf[from + k];
            break;
        }
        case 4:
            if (rng() % 8 == 0)
                buf.resize(pos);
            break;
        case 5:
            buf[pos] = uint8_t(buf[pos] + 1 - int(rng() % 3));
            break;
        }
    }
}

int main(int argc, char** argv)
{
    long iterations = 10000;
    unsigned seed = 1;
    const char* crashPath = "fuzz-current.luauc";
    std::vector<std::vector<uint8_t>> corpus;

    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            iterations = atol(argv[++i]);
        else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc)
            seed = unsigned(strtoul(argv[++i], nullptr, 10));
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
            crashPath = argv[++i];
        else
        {
            std::vector<uint8_t> data = readFile(argv[i]);
            if (!data.empty())
                corpus.push_back(std::move(data));
        }
    }
    if (corpus.empty())
    {
        fprintf(stderr, "usage: %s [-n iterations] [-s seed] [-o current.luauc] corpus.luauc...\n", argv[0]);
        return 2;
    }

    std::mt19937 rng(seed);
    for (long it = 0; it < iterations; ++it)
    {
        std::vector<uint8_t> buf = corpus[rng() % corpus.size()];
        mutate(buf, rng);
        {
            std::ofstream out(crashPath, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size()));
        }
        runOne(buf.data(), buf.size());
        if ((it + 1) % 1000 == 0)
            fprintf(stderr, "%ld iterations\n", it + 1);
    }
    remove(crashPath);
    fprintf(stderr, "done: %ld iterations, no crash\n", iterations);
    return 0;
}
#endif
