cmake_minimum_required(VERSION 3.25)
project(WinZeroStudio LANGUAGES CXX RC)
find_package(WinZero CONFIG REQUIRED COMPONENTS core)
winzero_add_app(WinZeroStudio NAME "WinZero Studio" HOT_SOURCES main.cpp)
