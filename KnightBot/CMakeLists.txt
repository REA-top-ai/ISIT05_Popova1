cmake_minimum_required(VERSION 3.28)

project(KnightBot)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_PREFIX_PATH "$ENV{HOME}/Downloads/kf-sdk-Linux-x86_64/native-sdk")

set(OPENSSL_ROOT_DIR "/opt/homebrew/opt/openssl@3")

find_package(kf.sdk CONFIG REQUIRED)

add_executable(KnightBot
        main.cpp
        strategy.cpp
        strategy.h
)
target_link_libraries(KnightBot PRIVATE kf::sdk)