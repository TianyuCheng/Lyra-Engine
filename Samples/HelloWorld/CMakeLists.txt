cmake_minimum_required(VERSION 3.21)

project(HelloWorld VERSION 0.1.0 LANGUAGES CXX)

find_package(Lyra-Engine REQUIRED)

lyra_project(HelloWorld
  HEADERS
    Source/SpinComponent.h
)
