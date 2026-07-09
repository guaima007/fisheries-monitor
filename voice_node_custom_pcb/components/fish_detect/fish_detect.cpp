#include "fish_detect.hpp"

#include "esp_log.h"

#if CONFIG_ESPDET_DETECT_MODEL_IN_FLASH_RODATA
extern const uint8_t fish_detect_espdl[] asm("_binary_fish_detect_espdl_start");
static const char *path = (const char *)fish_detect_espdl;
#elif CONFIG_ESPDET_DETECT_MODEL_IN_FLASH_PARTITION
static const char *path = "espdet_det";
#else
#include <filesystem>
#if !defined(CONFIG_BSP_SD_MOUNT_POINT)
#define CONFIG_BSP_SD_MOUNT_POINT "/sdcard"
#endif
#endif

namespace fish_detect {
ESPDet::ESPDet(const char *model_name, float score_thr, float nms_thr)
{
#if !CONFIG_ESPDET_DETECT_MODEL_IN_SDCARD
    m_model =
        new dl::Model(path, model_name, static_cast<fbs::model_location_type_t>(CONFIG_ESPDET_DETECT_MODEL_LOCATION));
#else
    auto sd_path = std::filesystem::path(CONFIG_BSP_SD_MOUNT_POINT) / CONFIG_ESPDET_DETECT_MODEL_SDCARD_DIR / model_name;
    m_model = new dl::Model(sd_path.c_str(), fbs::MODEL_LOCATION_IN_SDCARD);
#endif
    m_model->minimize();
    m_image_preprocessor = new dl::image::ImagePreprocessor(m_model, {0, 0, 0}, {255, 255, 255});
    m_image_preprocessor->enable_letterbox({114, 114, 114});
    m_postprocessor = new dl::detect::ESPDetPostProcessor(
        m_model, m_image_preprocessor, score_thr, nms_thr, 1, {{8, 8, 4, 4}, {16, 16, 8, 8}, {32, 32, 16, 16}});
}
} // namespace fish_detect

FishDetect::FishDetect(model_type_t model_type, bool lazy_load) : m_model_type(model_type)
{
    switch (model_type) {
    case model_type_t::ESPDET_PICO_224_224_FISH:
        m_score_thr[0] = fish_detect::ESPDet::default_score_thr;
        m_nms_thr[0] = fish_detect::ESPDet::default_nms_thr;
        break;
    }
    if (lazy_load) {
        m_model = nullptr;
    } else {
        load_model();
    }
}

void FishDetect::load_model()
{
    switch (m_model_type) {
    case model_type_t::ESPDET_PICO_224_224_FISH:
#if CONFIG_FLASH_ESPDET_PICO_224_224_FISH || CONFIG_ESPDET_DETECT_MODEL_IN_SDCARD
        m_model = new fish_detect::ESPDet("espdet_pico_224_224_fish.espdl", m_score_thr[0], m_nms_thr[0]);
#else
        ESP_LOGE("fish_detect", "espdet_pico_224_224_fish is not selected in menuconfig");
#endif
        break;
    }
}
