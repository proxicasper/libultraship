#include "fast/NodeMaterials.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <sstream>
#include <unordered_map>

#include <spdlog/spdlog.h>

#include "ship/Context.h"
#include "ship/resource/ResourceManager.h"
#include "ship/resource/archive/ArchiveManager.h"

namespace Fast {

namespace {

constexpr const char* kSuffix = "_nodes";
constexpr size_t kMaxProgram = 256 * 1024;

struct Library {
    bool loaded = false;
    std::deque<NodeMaterial> materials; // number 1 is the first
    std::unordered_map<std::string, int> byTexture;
};

Library& GetLibrary() {
    static Library library;
    return library;
}

bool IsWordCharacter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

void LoadLibrary(Library& library) {
    library.loaded = true;
    auto archives = Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();
    auto files = archives->ListFiles(std::string("*") + kSuffix);
    if (files == nullptr) {
        return;
    }
    for (const std::string& name : *files) {
        auto file = archives->LoadFile(name);
        if (file == nullptr || file->Buffer == nullptr) {
            continue;
        }
        NodeMaterial material;
        std::string error;
        const size_t start = std::min(file->BufferOffset, file->Buffer->size());
        if (!ParseNodeMaterial(std::string(file->Buffer->begin() + start, file->Buffer->end()), material, error)) {
            SPDLOG_ERROR("Node material {}: {}", name, error);
            continue;
        }
        material.path = name;
        library.materials.push_back(std::move(material));
        library.byTexture[name.substr(0, name.size() - strlen(kSuffix))] = (int)library.materials.size();
    }
    if (!library.materials.empty()) {
        SPDLOG_INFO("{} node materials", library.materials.size());
    }
}

} // namespace

bool ParseNodeMaterial(const std::string& text, NodeMaterial& material, std::string& error) {
    if (text.size() > kMaxProgram) {
        error = "too long";
        return false;
    }
    std::istringstream lines(text);
    std::string line;
    auto next = [&]() {
        if (!std::getline(lines, line)) {
            return false;
        }
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        return true;
    };
    if (!next() || line != "SHIPNODES 1") {
        error = "not a node material this version can read";
        return false;
    }
    bool found = false;
    while (next()) {
        if (line == "---") {
            found = true;
            break;
        }
        std::istringstream words(line);
        std::string kind, path, wrap;
        words >> kind >> path >> wrap;
        if (kind != "image" || path.empty() || (wrap != "repeat" && wrap != "clamp" && wrap != "mirror")) {
            error = "unexpected line: " + line;
            return false;
        }
        material.images.push_back({ path, wrap == "clamp" ? 2u : wrap == "mirror" ? 1u : 0u });
    }
    if (!found || material.images.size() > MAX_NODE_IMAGES) {
        error = found ? "too many images" : "no program";
        return false;
    }
    material.code = text.substr((size_t)lines.tellg() == (size_t)-1 ? text.size() : (size_t)lines.tellg());
    for (size_t i = 0; i < material.code.size();) {
        const char c = material.code[i];
        if (!IsWordCharacter(c)) {
            if (strchr(" \t\r\n.,;()+-*/<>=?:!&|", c) == nullptr || c == '\0' ||
                (c == '/' && i + 1 < material.code.size() &&
                 (material.code[i + 1] == '*' || material.code[i + 1] == '/'))) {
                error = std::string("unexpected character ") + c;
                return false;
            }
            i++;
            continue;
        }
        size_t end = i;
        while (end < material.code.size() && IsWordCharacter(material.code[end])) {
            end++;
        }
        const std::string word = material.code.substr(i, end - i);
        for (const char* banned : { "for", "while", "do", "goto", "switch", "return", "discard", "asm" }) {
            if (word == banned) {
                error = "unexpected word " + word;
                return false;
            }
        }
        i = end;
    }
    return true;
}

bool HasNodeMaterials() {
    Library& library = GetLibrary();
    if (!library.loaded) {
        LoadLibrary(library);
    }
    return !library.materials.empty();
}

int FindNodeMaterial(const std::string& texturePath) {
    if (!HasNodeMaterials()) {
        return 0;
    }
    const Library& library = GetLibrary();
    auto found = library.byTexture.find(texturePath);
    return found == library.byTexture.end() || library.materials[found->second - 1].broken ? 0 : found->second;
}

const NodeMaterial* GetNodeMaterial(int id) {
    const Library& library = GetLibrary();
    return id > 0 && (size_t)id <= library.materials.size() ? &library.materials[id - 1] : nullptr;
}

void DisableNodeMaterial(int id, const std::string& reason) {
    Library& library = GetLibrary();
    if (id > 0 && (size_t)id <= library.materials.size()) {
        library.materials[id - 1].broken = true;
        SPDLOG_ERROR("Node material {} doesn't work and is turned off: {}", library.materials[id - 1].path, reason);
    }
}

} // namespace Fast
