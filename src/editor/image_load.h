/* Image files to RGBA pixels, through the editor's own copy of stb_image. Its functions are kept
 * static inside image_load.c: gpuic links its own stb_image, and the two must not collide. */
#ifndef PPEDIT_IMAGE_LOAD_H
#define PPEDIT_IMAGE_LOAD_H

#ifdef __cplusplus
extern "C"
{
#endif

    /* 4 bytes a pixel, straight alpha, top row first; free with image_free. NULL on failure, with
     * the reason in *error (static text). */
    unsigned char *image_load_rgba(const char *path, int *width, int *height, const char **error);
    void           image_free(unsigned char *pixels);

#ifdef __cplusplus
}
#endif

#endif
