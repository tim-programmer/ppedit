#include "image_load.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

unsigned char *image_load_rgba(const char *path, int *width, int *height, const char **error)
{
    int            channels = 0;
    unsigned char *px = stbi_load(path, width, height, &channels, 4);
    if (!px)
    {
        *error = stbi_failure_reason();
    }
    return px;
}

void image_free(unsigned char *pixels) { stbi_image_free(pixels); }
