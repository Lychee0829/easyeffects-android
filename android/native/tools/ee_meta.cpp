// Prints the effect metadata JSON (used to generate the Android app asset).
#include <cstdio>
#include "ee/engine.h"

int main() {
    const std::string json = ee::Engine::metadataJson();
    std::fwrite(json.data(), 1, json.size(), stdout);
    std::fputc('\n', stdout);
    return 0;
}
