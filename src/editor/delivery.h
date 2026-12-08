#ifndef FREEJ_EDITOR_DELIVERY_H
#define FREEJ_EDITOR_DELIVERY_H

#include "project.h"
extern "C" {
#include <libavutil/pixfmt.h>
}

namespace freej_edit {
enum class DeliveryPreset { reference, webm_sdr };

struct DeliveryVideo {
  AVColorPrimaries primaries=AVCOL_PRI_BT709;
  AVColorTransferCharacteristic transfer=AVCOL_TRC_BT709;
  Rational sample_aspect{1};
  int width=0, height=0, rotation=0;
};

DeliveryPreset delivery_preset(const std::string &name);
const char *delivery_name(DeliveryPreset preset);
void require_delivery(DeliveryPreset preset);
Json delivery_capabilities();
int delivery_channels(const Project &project);
DeliveryVideo validate_delivery(const Project &project,DeliveryPreset preset);
Json delivery_identity(const Project &project);
Json legacy_delivery_identity(const Project &project);
std::string identity_digest(const Json &identity);
void check_delivery_inputs(const Project &project);
Json verify_delivery(const Project &project,const std::filesystem::path &artifact, const std::string &target);
}
#endif
