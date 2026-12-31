/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

This software is based in part on the work of the Independent JPEG Group.  Source code has been derived from the
libjpeg archive, a separate package copyright to Thomas G. Lane.  Libjpeg is publicly available on terms that are not
related to this Package.  The original libjpeg source code can be obtained from http://www.ijg.org.

*********************************************************************************************************************/

#include <csetjmp>

#include <kotuku/main.h>
#include <kotuku/modules/image.h>
#include <kotuku/modules/display.h>
#include <kotuku/modules/filesystem.h>
#include <kotuku/modules/module.h>

#include "../image/image.h"

extern "C" {
#include "jpeglib.h"
#include "jerror.h"
}

JUMPTABLE_CORE
JUMPTABLE_DISPLAY

static OBJECTPTR clJPEG = nullptr;
static OBJECTPTR modDisplay = nullptr;

static ERR JPEG_Activate(extImage *);
static ERR JPEG_Init(extImage *);
static ERR JPEG_Query(extImage *);
static ERR JPEG_SaveImage(extImage *, struct acSaveImage *);

// Keep libjpeg state in the caller.  Each operation sets its own recovery point so that a decoder error
// never jumps over the destructor of a scoped bitmap or the decoder itself.

struct JpegDecoder {
   jpeg_decompress_struct Info = {};
   jpeg_error_mgr Error;
   std::jmp_buf Jump;

   JpegDecoder() = default;
   JpegDecoder(const JpegDecoder &) = delete;
   JpegDecoder & operator=(const JpegDecoder &) = delete;
   ~JpegDecoder() { jpeg_destroy_decompress(&Info); }

   ERR readHeader(extImage *);
   ERR decompress(objBitmap *);
};

// Custom data source manager for Kotuku objFile
typedef struct {
   struct jpeg_source_mgr pub;
   objFile *infile;
   JOCTET *buffer;
   boolean start_of_file;
} kotuku_source_mgr;

typedef kotuku_source_mgr *kotuku_src_ptr;

#define INPUT_BUF_SIZE 4096

// Initialize source
METHODDEF(void) init_kotuku_source(j_decompress_ptr cinfo) {
   kotuku_src_ptr src = (kotuku_src_ptr)cinfo->src;
   src->start_of_file = TRUE;
}

// Fill input buffer
METHODDEF(boolean) fill_kotuku_input_buffer(j_decompress_ptr cinfo) {
   kotuku_src_ptr src = (kotuku_src_ptr)cinfo->src;
   int nbytes;

   auto error = src->infile->read(std::span<int8_t>((int8_t *)src->buffer, INPUT_BUF_SIZE), &nbytes);
   if ((error != ERR::Okay) or (nbytes <= 0)) {
      if (src->start_of_file) ERREXIT(cinfo, JERR_INPUT_EMPTY);
      WARNMS(cinfo, JWRN_JPEG_EOF);
      src->buffer[0] = 0xFF;
      src->buffer[1] = JPEG_EOI;
      nbytes = 2;
   }

   src->pub.next_input_byte = src->buffer;
   src->pub.bytes_in_buffer = nbytes;
   src->start_of_file = FALSE;

   return TRUE;
}

// Skip input data
METHODDEF(void) skip_kotuku_input_data(j_decompress_ptr cinfo, long num_bytes) {
   kotuku_src_ptr src = (kotuku_src_ptr)cinfo->src;

   if (num_bytes > 0) {
      while (num_bytes > (long)src->pub.bytes_in_buffer) {
         num_bytes -= (long)src->pub.bytes_in_buffer;
         (void)fill_kotuku_input_buffer(cinfo);
      }
      src->pub.next_input_byte += (size_t)num_bytes;
      src->pub.bytes_in_buffer -= (size_t)num_bytes;
   }
}

// Terminate source
METHODDEF(void) term_kotuku_source(j_decompress_ptr cinfo) {
   // No work necessary here
}

// Set up data source for reading from Kotuku objFile
static void jpeg_kotuku_src(j_decompress_ptr cinfo, objFile *infile) {
   kotuku_src_ptr src;

   if (cinfo->src IS nullptr) {
      cinfo->src = (struct jpeg_source_mgr *)
         (*cinfo->mem->alloc_small)((j_common_ptr)cinfo, JPOOL_PERMANENT,
                                   sizeof(kotuku_source_mgr));
      src = (kotuku_src_ptr)cinfo->src;
      src->buffer = (JOCTET *)
         (*cinfo->mem->alloc_small)((j_common_ptr)cinfo, JPOOL_PERMANENT,
                                   INPUT_BUF_SIZE * sizeof(JOCTET));
   }

   src = (kotuku_src_ptr)cinfo->src;
   src->pub.init_source = init_kotuku_source;
   src->pub.fill_input_buffer = fill_kotuku_input_buffer;
   src->pub.skip_input_data = skip_kotuku_input_data;
   src->pub.resync_to_restart = jpeg_resync_to_restart;
   src->pub.term_source = term_kotuku_source;
   src->infile = infile;
   src->pub.bytes_in_buffer = 0;
   src->pub.next_input_byte = nullptr;
}

// Custom destination manager for saving
typedef struct {
   struct jpeg_destination_mgr pub;
   objFile *outfile;
   JOCTET *buffer;
} kotuku_destination_mgr;

typedef kotuku_destination_mgr *kotuku_dest_ptr;

#define OUTPUT_BUF_SIZE 4096

// Initialize destination
METHODDEF(void) init_kotuku_destination(j_compress_ptr cinfo) {
   kotuku_dest_ptr dest = (kotuku_dest_ptr)cinfo->dest;
   dest->buffer = (JOCTET *)
      (*cinfo->mem->alloc_small)((j_common_ptr)cinfo, JPOOL_IMAGE, OUTPUT_BUF_SIZE * sizeof(JOCTET));
   dest->pub.next_output_byte = dest->buffer;
   dest->pub.free_in_buffer = OUTPUT_BUF_SIZE;
}

// Empty output buffer
METHODDEF(boolean) empty_kotuku_output_buffer(j_compress_ptr cinfo) {
   kotuku_dest_ptr dest = (kotuku_dest_ptr)cinfo->dest;

   if (dest->outfile->write(std::span<const int8_t>((const int8_t *)dest->buffer, OUTPUT_BUF_SIZE)) != ERR::Okay) {
      ERREXIT(cinfo, JERR_FILE_WRITE);
   }

   dest->pub.next_output_byte = dest->buffer;
   dest->pub.free_in_buffer = OUTPUT_BUF_SIZE;

   return TRUE;
}

// Terminate destination
METHODDEF(void) term_kotuku_destination(j_compress_ptr cinfo) {
   kotuku_dest_ptr dest = (kotuku_dest_ptr)cinfo->dest;
   int datacount = OUTPUT_BUF_SIZE - dest->pub.free_in_buffer;

   if (datacount > 0) {
      if (dest->outfile->write(std::span<const int8_t>((const int8_t *)dest->buffer, datacount)) != ERR::Okay) {
         ERREXIT(cinfo, JERR_FILE_WRITE);
      }
   }
}

// Set up destination for writing to Kotuku objFile
static void jpeg_kotuku_dest(j_compress_ptr cinfo, objFile *outfile) {
   kotuku_dest_ptr dest;

   if (cinfo->dest IS nullptr) {
      cinfo->dest = (struct jpeg_destination_mgr *)
         (*cinfo->mem->alloc_small)((j_common_ptr)cinfo, JPOOL_PERMANENT,
                                   sizeof(kotuku_destination_mgr));
   }

   dest = (kotuku_dest_ptr)cinfo->dest;
   dest->pub.init_destination = init_kotuku_destination;
   dest->pub.empty_output_buffer = empty_kotuku_output_buffer;
   dest->pub.term_destination = term_kotuku_destination;
   dest->outfile = outfile;
}

//********************************************************************************************************************

static void jpeg_decode_error(j_common_ptr Cinfo)
{
   char message[JMSG_LENGTH_MAX];
   Cinfo->err->format_message(Cinfo, message);
   kt::Log("JPEG").warning("%s", message);
   std::longjmp(((JpegDecoder *)Cinfo->client_data)->Jump, 1);
}

//********************************************************************************************************************

ERR JpegDecoder::readHeader(extImage *Self)
{
   if (!Self->prvFile) {
      std::string_view path;
      if (Self->getPath(path) != ERR::Okay) return ERR::GetField;

      Self->prvFile = objFile::create::local(fl::Path(path), fl::Flags(FL::READ|FL::APPROXIMATE));
      if (!Self->prvFile) return ERR::File;
   }

   if (auto error = Self->prvFile->seekStart(0); error != ERR::Okay) return error;

   Info.err = jpeg_std_error(&Error);
   Error.error_exit = jpeg_decode_error;
   Info.client_data = this;
   if (setjmp(Jump)) return ERR::InvalidData;

   jpeg_create_decompress(&Info);
   jpeg_kotuku_src(&Info, Self->prvFile);
   if (jpeg_read_header(&Info, TRUE) != JPEG_HEADER_OK) return ERR::InvalidData;
   if ((Info.out_color_space != JCS_RGB) and (Info.out_color_space != JCS_GRAYSCALE) and
       (Info.out_color_space != JCS_CMYK)) return ERR::NoSupport;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR JPEG_Activate(extImage *Self)
{
   kt::Log log;
   auto bmp = Self->Bitmap;

   // A failed scan can leave an initialised bitmap with incomplete pixels.
   if (bmp->initialised()) return Self->Cached ? ERR::Okay : ERR::Decompression;

   JpegDecoder decoder;
   if (auto error = decoder.readHeader(Self); error != ERR::Okay) return error;

   auto &cinfo = decoder.Info;
   bmp->Width  = cinfo.image_width;
   bmp->Height = cinfo.image_height;
   if (!Self->DisplayWidth)   Self->DisplayWidth  = bmp->Width;
   if (!Self->DisplayHeight)  Self->DisplayHeight = bmp->Height;
   if (bmp->Type IS BMP::NIL) bmp->Type           = BMP::CHUNKY;
   if (!bmp->BitsPerPixel)    bmp->BitsPerPixel   = 32;

   if (((Self->Flags & PCF::NO_PALETTE) != PCF::NIL) and (bmp->BitsPerPixel <= 8)) {
      bmp->BitsPerPixel = 32;
   }

   if (acQuery(bmp) != ERR::Okay) return ERR::Query;
   if (InitObject(bmp) != ERR::Okay) return ERR::Init;

   if (bmp->BitsPerPixel >= 24) {
      if (auto error = decoder.decompress(bmp); error != ERR::Okay) return error;
   }
   else {
      log.trace("Dest BPP of %d requires dithering.", bmp->BitsPerPixel);

      objBitmap::create tmp = { fl::Width(bmp->Width), fl::Height(bmp->Height), fl::BitsPerPixel(24) };
      if (!tmp.ok()) return tmp.error;
      if (auto error = decoder.decompress(*tmp); error != ERR::Okay) return error;
      if (auto error = gfx::CopyArea(*tmp, bmp, BAF::DITHER, 0, 0, bmp->Width, bmp->Height, 0, 0);
          error != ERR::Okay) return error;
   }

   Self->Cached = true;
   FreeResource(Self->prvFile);
   Self->prvFile = nullptr;

   return ERR::Okay;
}

//********************************************************************************************************************

ERR JpegDecoder::decompress(objBitmap *Bitmap)
{
   kt::Log log;
   if (setjmp(Jump)) return ERR::Decompression;

   jpeg_start_decompress(&Info);
   log.trace("Unpacking data to a %dbpp Bitmap...", Bitmap->BitsPerPixel);

   int row_stride = Info.output_width * Info.output_components;
   JSAMPARRAY buffer = Info.mem->alloc_sarray((j_common_ptr)&Info, JPOOL_IMAGE, row_stride, 1);
   for (JDIMENSION y=0; Info.output_scanline < Info.output_height; y++) {
      jpeg_read_scanlines(&Info, buffer, 1);
      JSAMPROW row = buffer[0];

      if (Info.out_color_space IS JCS_RGB) {
         for (JDIMENSION x=0; x < Info.output_width; x++, row += 3) {
            RGB8 rgb(row[0], row[1], row[2]);
            Bitmap->DrawUCRPixel(Bitmap, x, y, &rgb);
         }
      }
      else if (Info.out_color_space IS JCS_CMYK) {
         // libjpeg converts YCCK to CMYK.  Adobe JPEGs already store inverted ink levels.
         const int invert = Info.saw_Adobe_marker ? 0 : 255;
         for (JDIMENSION x=0; x < Info.output_width; x++, row += 4) {
            const int black = row[3] ^ invert;
            RGB8 rgb(((row[0] ^ invert) * black + 127) / 255,
                     ((row[1] ^ invert) * black + 127) / 255,
                     ((row[2] ^ invert) * black + 127) / 255);
            Bitmap->DrawUCRPixel(Bitmap, x, y, &rgb);
         }
      }
      else {
         for (JDIMENSION x=0; x < Info.output_width; x++) {
            RGB8 rgb(row[x], row[x], row[x]);
            Bitmap->DrawUCRPixel(Bitmap, x, y, &rgb);
         }
      }
   }

   jpeg_finish_decompress(&Info);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR JPEG_Init(extImage *Self)
{
   kt::Log log;
   std::span<int8_t> buffer;
   std::string_view path;

   Self->getPath(path);

   if (path.empty() or ((Self->Flags & PCF::NEW) != PCF::NIL)) {
      // A new image needs bitmap dimensions and colours supplied by the caller.

      if (!Self->Bitmap->Width) Self->Bitmap->Width = Self->DisplayWidth;
      if (!Self->Bitmap->Height) Self->Bitmap->Height = Self->DisplayHeight;

      if ((Self->Bitmap->Width) and (Self->Bitmap->Height)) {
         if (!InitObject(Self->Bitmap)) {
            Self->Cached = true;
            return ERR::Okay;
         }
         else return log.warning(ERR::Init);
      }
      else return log.warning(ERR::FieldNotSet);
   }
   else if (!Self->getHeader(buffer)) {
      // Match the start of image and the next marker prefix.  JFIF and Exif segments are optional.
      if ((uint8_t(buffer[0]) IS 0xff) and (uint8_t(buffer[1]) IS 0xd8) and (uint8_t(buffer[2]) IS 0xff)) {
         log.msg("The file is a JPEG image.");
         Self->Cached = false;
         if ((Self->Flags & PCF::LAZY) != PCF::NIL) return ERR::Okay;
         return acActivate(Self);
      }
      else log.msg("The \"%.*s\" file is not a JPEG image.", int(path.size()), path.empty() ? "" : path.data());
   }

   return ERR::NoSupport;
}

//********************************************************************************************************************

static ERR JPEG_Query(extImage *Self)
{
   kt::Log log;
   log.branch();

   JpegDecoder decoder;
   if (auto error = decoder.readHeader(Self); error != ERR::Okay) return error;

   auto bmp = Self->Bitmap;
   auto &cinfo = decoder.Info;
   if (!bmp->Width)           bmp->Width          = cinfo.image_width;
   if (!bmp->Height)          bmp->Height         = cinfo.image_height;
   if (!Self->DisplayWidth)   Self->DisplayWidth  = bmp->Width;
   if (!Self->DisplayHeight)  Self->DisplayHeight = bmp->Height;
   if (bmp->Type IS BMP::NIL) bmp->Type           = BMP::CHUNKY;
   if (!bmp->BitsPerPixel) {
      bmp->BitsPerPixel = 24;
      bmp->BytesPerPixel = 3;
   }

   return acQuery(bmp);
}

//********************************************************************************************************************

static ERR JPEG_SaveImage(extImage *Self, struct acSaveImage *Args)
{
   kt::Log log;

   if (Args) log.branch("Dest: %d, ClassID: $%.8x", Args->Dest ? Args->Dest->UID : 0, unsigned(Args->ClassID));
   else log.branch();

   if ((Args) and (Args->ClassID != CLASSID::NIL) and (Args->ClassID != CLASSID::JPEG)) {
      if (auto other_class = FindClass(Args->ClassID))  {
         if (other_class->BaseClassID IS CLASSID::IMAGE) {
            std::span<ActionEntry> at;
            if ((!other_class->getActionTable(at)) and (at[int(AC::SaveImage)].PerformAction)) {
               return at[int(AC::SaveImage)].PerformAction(Self, Args);
            }
            else return log.warning(ERR::NoSupport);
         }
         else return log.warning(ERR::WrongClass);
      }
      else return log.warning(ERR::NotFound);
   }

   OBJECTPTR file = nullptr;

   if ((Args) and (Args->Dest)) file = Args->Dest;
   else {
      std::string_view path;
      if (Self->getPath(path) != ERR::Okay) return log.warning(ERR::MissingPath);

      if (!(file = objFile::create::local(fl::Path(path), fl::Flags(FL::NEW|FL::WRITE)))) {
         return log.warning(ERR::CreateObject);
      }
   }

   // Allocate jpeg structures

   struct jpeg_compress_struct cinfo;
   struct jpeg_error_mgr jerr;
   cinfo.err = jpeg_std_error((struct jpeg_error_mgr *)&jerr);
   jpeg_create_compress(&cinfo);
   jpeg_kotuku_dest(&cinfo, (objFile *)file);

   cinfo.image_width      = Self->Bitmap->Width; 	// image width and height, in pixels
   cinfo.image_height     = Self->Bitmap->Height;
   cinfo.input_components = 3;	// # of color components per pixel
   cinfo.in_color_space   = JCS_RGB; // colorspace of input image
   jpeg_set_defaults(&cinfo);

   jpeg_set_quality(&cinfo, (Self->Quality * 255) / 100, TRUE); // Quality is between 1 and 255 (lower is better)

   jpeg_start_compress(&cinfo, TRUE);

   {
      auto buffer = std::make_unique<uint8_t[]>(3 * Self->Bitmap->Width);
      JSAMPROW row_pointer[1];
      RGB8 rgb;

      for (int y=0; y < Self->Bitmap->Height; y++) {
         row_pointer[0] = buffer.get();
         int16_t index = 0;
         for (int x=0; x < Self->Bitmap->Width; x++) {
            Self->Bitmap->ReadUCRPixel(Self->Bitmap, x, y, &rgb);
            buffer[index++] = rgb.Red;
            buffer[index++] = rgb.Green;
            buffer[index++] = rgb.Blue;
         }
         jpeg_write_scanlines(&cinfo, row_pointer, 1);
      }
   }

   jpeg_finish_compress(&cinfo);
   jpeg_destroy_compress(&cinfo);

   if (file) {
      if ((Args) and (Args->Dest));
      else FreeResource(file);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ActionArray clActions[] = {
   { AC::Activate,  JPEG_Activate },
   { AC::Init,      JPEG_Init },
   { AC::Query,     JPEG_Query },
   { AC::SaveImage, JPEG_SaveImage },
   { AC::NIL, nullptr }
};

//********************************************************************************************************************

static ERR MODInit(OBJECTPTR argModule, struct CoreBase *argCoreBase)
{
   CoreBase = argCoreBase;

   if (objModule::load("display", &modDisplay, &DisplayBase) != ERR::Okay) return ERR::InitModule;

   objModule::create pic = { fl::Name("image") }; // Load our dependency ahead of class registration

   clJPEG = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::IMAGE),
      fl::ClassID(CLASSID::JPEG),
      fl::Name("JPEG"),
      fl::Category(CCF::GRAPHICS),
      fl::FileExtension("jpeg|jpg|jfif"),
      fl::FileDescription("JPEG Image"),
      fl::FileHeader("[0:$ffd8ff]"),
      fl::Actions(clActions),
      fl::Path(MOD_PATH));

   return clJPEG ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

static ERR MODExpunge(void)
{
   if (modDisplay) { FreeResource(modDisplay); modDisplay = nullptr; }
   if (clJPEG)     { FreeResource(clJPEG);     clJPEG = nullptr; }
   return ERR::Okay;
}

//********************************************************************************************************************

KOTUKU_MOD(MODInit, nullptr, nullptr, MODExpunge, nullptr, MOD_IDL, nullptr)
extern "C" struct ModHeader * register_jpeg_module() { return &ModHeader; }
