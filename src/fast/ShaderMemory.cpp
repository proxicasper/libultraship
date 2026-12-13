#include "fast/ShaderMemory.h"

#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "fast/interpreter.h"
#include "ship/Context.h"

namespace Fast {
namespace {

typedef std::pair<uint64_t, uint64_t> Ids;

// Change this when the numbers start to mean something else (SHADER_OPT, SHADER_ID_SHIFT, the combiner's inputs).
constexpr const char* HEADER = "2Ship shader list 1";
constexpr size_t MOST = 2000;

const Ids sKnown[] = {
#include "KnownShaders.inc"
};

std::set<Ids> sSeen;
std::vector<Ids> sWaiting; // the last one is built first
size_t sTotal = 0;
bool sRead = false;

std::string FilePath() {
    return Ship::Context::GetPathRelativeToAppDirectory("shaderlist.txt");
}

// A damaged line must not reach the shader builder, which gives up on nonsense.
uint32_t Check(const Ids& ids) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t v : { ids.first, ids.second }) {
        h = (h ^ v) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    return (uint32_t)(h ^ h >> 32);
}

bool BelongsToTheGame(uint64_t id1) {
    return ShaderIdUnmask(id1) == -1;
}

void Read() {
    sRead = true;
    std::vector<Ids> list;
    const auto add = [&list](const Ids& ids) {
        if (BelongsToTheGame(ids.second) && sSeen.size() < MOST && sSeen.insert(ids).second) {
            list.push_back(ids);
        }
    };
    for (const Ids& ids : sKnown) {
        if (ids.second != 0) {
            add(ids);
        }
    }
    std::ifstream in(FilePath());
    std::string line;
    if (std::getline(in, line) && line == HEADER) {
        while (std::getline(in, line)) {
            Ids ids;
            uint32_t check;
            if (sscanf(line.c_str(), "%" SCNx64 " %" SCNx64 " %" SCNx32, &ids.first, &ids.second, &check) == 3 &&
                check == Check(ids)) {
                add(ids);
            }
        }
    } else {
        in.close();
        std::ofstream(FilePath(), std::ios::trunc) << HEADER << "\n";
    }
    sWaiting.assign(list.rbegin(), list.rend());
    sTotal = sWaiting.size();
}

} // namespace

void ShaderMemory::Remember(uint64_t id0, uint64_t id1) {
    if (!sRead) {
        Read();
    }
    const Ids ids(id0, id1);
    if (!BelongsToTheGame(id1) || sSeen.size() >= MOST || !sSeen.insert(ids).second) {
        return;
    }
    char line[64];
    snprintf(line, sizeof(line), "%016" PRIx64 " %016" PRIx64 " %08" PRIx32 "\n", id0, id1, Check(ids));
    std::ofstream(FilePath(), std::ios::app) << line;
}

bool ShaderMemory::Next(Ids& ids) {
    if (!sRead) {
        Read();
    }
    if (sWaiting.empty()) {
        return false;
    }
    ids = sWaiting.back();
    sWaiting.pop_back();
    return true;
}

size_t ShaderMemory::Left() {
    if (!sRead) {
        Read();
    }
    return sWaiting.size();
}

size_t ShaderMemory::Total() {
    return sTotal;
}

} // namespace Fast
