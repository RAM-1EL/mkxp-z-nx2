#ifdef GLSLES

#ifdef FRAGMENT_SHADER
/* Only the fragment shader has no default float precision.
 * highp where the GPU has it: texture coordinates are normalized, and with
 * a 16-bit mediump (zink on NVK, Mali...) a large tileset atlas is sampled
 * several texels off, which draws lines between tiles and smears sprites. */
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
#endif

#else

/* Desktop GLSL doesn't know about these */
#define highp
#define mediump
#define lowp

#endif
