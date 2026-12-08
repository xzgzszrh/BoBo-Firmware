/* SILK-only stand-in for celt/celt_encoder.c (BoBoOS build of libopus).

   BoBoOS only encodes 16 kHz speech (the xiaozhi uplink) and puts the
   encoder in SILK-only mode (OPUS_SET_FORCE_MODE(MODE_SILK_ONLY), see
   src/ai/OpusCodec.cpp), so the CELT encoder never runs. Replacing it lets
   the linker drop the CELT analysis and quantisation code, which the 4.7"
   build has no flash for. The CELT decoder is untouched.

   opus_encoder.c still sizes, initialises and configures a CELT encoder and
   reads its mode for the high-band gain fades, so this keeps that interface.
   The mode is the static 48 kHz one the decoder uses as well. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdarg.h>

#include "celt.h"
#include "modes.h"
#include "opus_defines.h"

struct OpusCustomEncoder {
   const OpusCustomMode *mode;
};

int celt_encoder_get_size(int channels)
{
   (void)channels;
   return sizeof(struct OpusCustomEncoder);
}

int celt_encoder_init(CELTEncoder *st, opus_int32 sampling_rate, int channels, int arch)
{
   (void)sampling_rate;
   (void)channels;
   (void)arch;
   st->mode = opus_custom_mode_create(48000, 960, NULL);
   return st->mode ? OPUS_OK : OPUS_INTERNAL_ERROR;
}

int celt_encode_with_ec(CELTEncoder * OPUS_RESTRICT st, const opus_val16 * pcm, int frame_size,
      unsigned char *compressed, int nbCompressedBytes, ec_enc *enc)
{
   /* Only reachable outside SILK-only mode. */
   (void)st;
   (void)pcm;
   (void)frame_size;
   (void)compressed;
   (void)nbCompressedBytes;
   (void)enc;
   return OPUS_UNIMPLEMENTED;
}

int opus_custom_encoder_ctl(CELTEncoder * OPUS_RESTRICT st, int request, ...)
{
   va_list ap;
   va_start(ap, request);
   switch (request)
   {
      case CELT_GET_MODE_REQUEST:
      {
         const CELTMode **value = va_arg(ap, const CELTMode**);
         *value = st->mode;
         break;
      }
      case OPUS_GET_FINAL_RANGE_REQUEST:
      {
         opus_uint32 *value = va_arg(ap, opus_uint32*);
         *value = 0;
         break;
      }
      case OPUS_GET_PHASE_INVERSION_DISABLED_REQUEST:
      {
         opus_int32 *value = va_arg(ap, opus_int32*);
         *value = 0;
         break;
      }
      default:
         /* Setters: there is nothing to configure. */
         break;
   }
   va_end(ap);
   return OPUS_OK;
}
