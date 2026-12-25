#include "jpeg-texture.h"

#include <bits/types/FILE.h>
#include <jpeglib.h>
#include <setjmp.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

namespace zennist {

namespace {
// libjpeg's default error handler exits the process (which would end the
// session: Zen stops when this app does); jump back and fail instead
struct JpegError {
  struct jpeg_error_mgr mgr;
  jmp_buf jump;
};

void
JpegErrorExit(j_common_ptr cinfo)
{
  (*cinfo->err->output_message)(cinfo);
  longjmp(reinterpret_cast<JpegError *>(cinfo->err)->jump, 1);
}
}  // namespace

JpegTexture::JpegTexture(zukou::System *system, const char *texture_path)
    : Texture(system), pool_(system), texture_path_(texture_path)
{}

JpegTexture::~JpegTexture()
{
  if (fd_ != 0) {
    close(fd_);
  }
}

bool
JpegTexture::Load()
{
  FILE *fp;
  struct jpeg_decompress_struct cinfo;
  static JpegError err;  // static: survives the longjmp
  uint32_t width, height;
  int channel;
  size_t size;
  volatile bool result = false;

  if (loaded_) {
    fprintf(stderr, "JpegTexture::Load -- texture already loaded\n");
    goto err;
  }
  loaded_ = true;

  fp = fopen(texture_path_, "rb");
  if (fp == nullptr) {
    fprintf(stderr, "JpegTexture::Load -- failed to open %s\n", texture_path_);
    goto err;
  }

  cinfo.err = jpeg_std_error(&err.mgr);
  err.mgr.error_exit = JpegErrorExit;
  if (setjmp(err.jump)) {
    fprintf(stderr, "JpegTexture::Load -- %s is not a readable JPEG\n",
        texture_path_);
    jpeg_destroy_decompress(&cinfo);
    fclose(fp);
    return false;
  }
  jpeg_create_decompress(&cinfo);

  jpeg_stdio_src(&cinfo, fp);

  jpeg_read_header(&cinfo, true);

  cinfo.out_color_space = JCS_EXT_RGBA;

  if (jpeg_start_decompress(&cinfo) == false) {
    fclose(fp);
    fprintf(stderr, "JpegTexture::Load -- failed to decompress jpeg image\n");
    goto err_destroy_decompress;
  }

  width = cinfo.output_width;
  height = cinfo.output_height;
  channel = cinfo.output_components;

  size = channel * width * height;

  fd_ = zukou::Util::CreateAnonymousFile(size);
  if (fd_ <= 0) goto err_finish_decompress;
  if (!pool_.Init(fd_, size)) goto err_finish_decompress;
  if (!texture_buffer_.Init(&pool_, 0, size)) goto err_finish_decompress;

  {
    JSAMPLE *data = static_cast<JSAMPLE *>(
        mmap(nullptr, size, PROT_WRITE, MAP_SHARED, fd_, 0));

    uint32_t scanned_lines = 0;
    while (scanned_lines < height) {
      JSAMPROW row = data + channel * width * scanned_lines;
      scanned_lines +=
          jpeg_read_scanlines(&cinfo, &row, height - scanned_lines);
    }

    munmap(data, size);
  }

  Image2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA,
      GL_UNSIGNED_BYTE, &texture_buffer_);

  result = true;

err_finish_decompress:
  jpeg_finish_decompress(&cinfo);

err_destroy_decompress:
  jpeg_destroy_decompress(&cinfo);
  fclose(fp);

err:
  return result;
}

}  // namespace zennist
