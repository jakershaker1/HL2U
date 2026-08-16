#include "platform_wiiu.h"
#include <iostream>

namespace wiiu {

bool init() {
    std::cout << "WiiU platform layer initialized (stub)." << std::endl;
    // TODO: add real WiiU init using Nilusr platform APIs and toolchain.
    return true;
}

void shutdown() {
    std::cout << "WiiU platform layer shutdown." << std::endl;
}

}
