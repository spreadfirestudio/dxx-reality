/* Descent Quest: Android has no desktop OpenGL headers. Some Rebirth files
 * include <GL/gl.h> even in OpenGL ES builds (on Linux, Mesa happens to
 * provide it), so map it to OpenGL ES 1.
 */
#pragma once
#include <GLES/gl.h>

typedef double GLdouble;
typedef double GLclampd;
