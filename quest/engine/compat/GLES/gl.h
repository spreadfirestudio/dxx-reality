/* Descent Quest: OpenGL ES 1 on top of OpenGL ES 3.
 *
 * D1X-Rebirth's OpenGL ES renderer is written for OpenGL ES 1.1 (fixed
 * function: matrix stacks, client vertex arrays, alpha test, texture
 * environment). VR on the Quest needs an OpenGL ES 3 context, so the Android
 * build puts this header in front of the system <GLES/gl.h>. It includes the
 * real OpenGL ES 3 header, adds the OpenGL ES 1 constants Rebirth uses, and
 * redirects the fixed-function calls (and the few core calls whose meaning
 * changes) to the dqgl_* emulation in quest/engine/dqgl/dqgl.cpp.
 */
#pragma once

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#ifdef __cplusplus
extern "C" {
#endif

/* OpenGL ES 1.x constants that OpenGL ES 3 does not define. */
#define GL_MODELVIEW                      0x1700
#define GL_PROJECTION                     0x1701
#define GL_TEXTURE                        0x1702
#define GL_MATRIX_MODE                    0x0BA0
#define GL_MODELVIEW_MATRIX               0x0BA6
#define GL_PROJECTION_MATRIX              0x0BA7
#define GL_TEXTURE_MATRIX                 0x0BA8
#define GL_VERTEX_ARRAY                   0x8074
#define GL_NORMAL_ARRAY                   0x8075
#define GL_COLOR_ARRAY                    0x8076
#define GL_TEXTURE_COORD_ARRAY            0x8078
#define GL_ALPHA_TEST                     0x0BC0
#define GL_ALPHA_TEST_FUNC                0x0BC1
#define GL_ALPHA_TEST_REF                 0x0BC2
#define GL_LIGHTING                       0x0B50
#define GL_FOG                            0x0B60
#define GL_POINT_SMOOTH                   0x0B10
#define GL_LINE_SMOOTH                    0x0B20
#define GL_COLOR_MATERIAL                 0x0B57
#define GL_NORMALIZE                      0x0BA1
#define GL_RESCALE_NORMAL                 0x803A
#define GL_TEXTURE_ENV                    0x2300
#define GL_TEXTURE_ENV_MODE               0x2200
#define GL_TEXTURE_ENV_COLOR              0x2201
#define GL_MODULATE                       0x2100
#define GL_DECAL                          0x2101
#define GL_ADD                            0x0104
#define GL_FLAT                           0x1D00
#define GL_SMOOTH                         0x1D01
#define GL_PERSPECTIVE_CORRECTION_HINT    0x0C50
#define GL_POINT_SMOOTH_HINT              0x0C51
#define GL_LINE_SMOOTH_HINT               0x0C52
#define GL_FOG_HINT                       0x0C54
#define GL_GENERATE_MIPMAP                0x8191

/* Fixed-function entry points, emulated. */
void dqgl_MatrixMode(GLenum mode);
void dqgl_LoadIdentity(void);
void dqgl_LoadMatrixf(const GLfloat *m);
void dqgl_MultMatrixf(const GLfloat *m);
void dqgl_PushMatrix(void);
void dqgl_PopMatrix(void);
void dqgl_Translatef(GLfloat x, GLfloat y, GLfloat z);
void dqgl_Scalef(GLfloat x, GLfloat y, GLfloat z);
void dqgl_Rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z);
void dqgl_Orthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f);
void dqgl_Frustumf(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f);
void dqgl_Color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void dqgl_Color4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a);
void dqgl_VertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void dqgl_ColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void dqgl_TexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void dqgl_EnableClientState(GLenum array);
void dqgl_DisableClientState(GLenum array);
void dqgl_AlphaFunc(GLenum func, GLfloat ref);
void dqgl_TexEnvi(GLenum target, GLenum pname, GLint param);
void dqgl_TexEnvf(GLenum target, GLenum pname, GLfloat param);
void dqgl_ShadeModel(GLenum mode);
void dqgl_PointSize(GLfloat size);

/* Core calls that need to see fixed-function state. */
void dqgl_Enable(GLenum cap);
void dqgl_Disable(GLenum cap);
GLboolean dqgl_IsEnabled(GLenum cap);
void dqgl_Hint(GLenum target, GLenum mode);
void dqgl_GetIntegerv(GLenum pname, GLint *data);
void dqgl_GetFloatv(GLenum pname, GLfloat *data);
void dqgl_GetBooleanv(GLenum pname, GLboolean *data);
void dqgl_DrawArrays(GLenum mode, GLint first, GLsizei count);
void dqgl_BlendFunc(GLenum src, GLenum dst);
void dqgl_BindTexture(GLenum target, GLuint texture);
void dqgl_DeleteTextures(GLsizei n, const GLuint *textures);
void dqgl_TexParameteri(GLenum target, GLenum pname, GLint param);
void dqgl_TexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels);
/* Rebirth's viewports and lines, scaled for the menus' image (build 72). */
void dqgl_Viewport(GLint x, GLint y, GLsizei width, GLsizei height);
void dqgl_LineWidth(GLfloat width);

#ifdef __cplusplus
}
#endif

#define glMatrixMode          dqgl_MatrixMode
#define glLoadIdentity        dqgl_LoadIdentity
#define glLoadMatrixf         dqgl_LoadMatrixf
#define glMultMatrixf         dqgl_MultMatrixf
#define glPushMatrix          dqgl_PushMatrix
#define glPopMatrix           dqgl_PopMatrix
#define glTranslatef          dqgl_Translatef
#define glScalef              dqgl_Scalef
#define glRotatef             dqgl_Rotatef
#define glOrthof              dqgl_Orthof
#define glFrustumf            dqgl_Frustumf
#define glColor4f             dqgl_Color4f
#define glColor4ub            dqgl_Color4ub
#define glVertexPointer       dqgl_VertexPointer
#define glColorPointer        dqgl_ColorPointer
#define glTexCoordPointer     dqgl_TexCoordPointer
#define glEnableClientState   dqgl_EnableClientState
#define glDisableClientState  dqgl_DisableClientState
#define glAlphaFunc           dqgl_AlphaFunc
#define glTexEnvi             dqgl_TexEnvi
#define glTexEnvf             dqgl_TexEnvf
#define glShadeModel          dqgl_ShadeModel
#define glPointSize           dqgl_PointSize
#define glEnable              dqgl_Enable
#define glDisable             dqgl_Disable
#define glIsEnabled           dqgl_IsEnabled
#define glHint                dqgl_Hint
#define glGetIntegerv         dqgl_GetIntegerv
#define glGetFloatv           dqgl_GetFloatv
#define glGetBooleanv         dqgl_GetBooleanv
#define glDrawArrays          dqgl_DrawArrays
#define glBlendFunc           dqgl_BlendFunc
#define glBindTexture         dqgl_BindTexture
#define glDeleteTextures      dqgl_DeleteTextures
#define glTexParameteri       dqgl_TexParameteri
#define glTexImage2D          dqgl_TexImage2D
#define glViewport            dqgl_Viewport
#define glLineWidth           dqgl_LineWidth
