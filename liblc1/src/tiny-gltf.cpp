// TinyGLTF is header-only in Conan; emit its parser and image writer once.
// Image decoding is provided by stb-image.cpp.
// Retain image URIs for the model texture cache without opening them during import.
#define TINYGLTF_NO_EXTERNAL_IMAGE
#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <tiny_gltf.h>
