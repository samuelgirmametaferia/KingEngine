#pragma once

#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#define KING_GLES 1
#else
#define GL_SILENCE_DEPRECATION 1
#include <OpenGL/gl3.h>
#define KING_GLES 0
#endif
