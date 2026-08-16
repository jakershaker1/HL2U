#include <iostream>
#include "platform_wiiu.h"

int main(int argc, char** argv) {
    std::cout << "HL2U engine_port stub running." << std::endl;
    if (!wiiu::init()) {
        std::cerr << "Failed to init WiiU platform layer." << std::endl;
        return 1;
    }

    // Engine initialization and Nilusr integration will go here.

    wiiu::shutdown();
    return 0;
}
