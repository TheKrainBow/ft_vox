#pragma once

#include "ft_vox.hpp"
#include "Camera.hpp"
#include "TextureType.hpp"

struct t_rgba {
	uint8_t r, g, b, a;
};


# define N_TEXTURES 14
# define TEXTURE_SIZE 16

class TextureManager {
	private:
		GLuint _textureArrayID = 0;
	public:
		TextureManager();
		~TextureManager();
		// Explicit GL teardown (safe to call multiple times)
		void shutdownGL();
		void loadTexturesArray(std::vector<std::pair<TextureType, std::string>> data);
		GLuint getTextureArray() const;
};
