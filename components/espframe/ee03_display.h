#pragma once

#ifdef ESPFRAME_EE03_DISPLAY
#include <memory>
#include <new>

#include "epaper_grayscale.h"
#include "esphome/components/it8951/it8951.h"

namespace esphome::espframe {

// The IT8951 driver owns the native buffer, SPI queue and GC16 waveform.
// Only the EE03 photo path needs direct access to the packed rows.
class EE03Display : public it8951::IT8951Display {
 public:
  using IT8951Display::IT8951Display;

  void update() override {
    if (this->renderer_) return;
    this->interrupted_ = false;
    IT8951Display::update();
  }

  void loop() override {
    const bool ready = this->initialised_;
    IT8951Display::loop();
    // A BUSY timeout resets and reinitialises the controller. The driver's
    // queue can then drain successfully without sending the interrupted frame.
    if (ready && !this->initialised_) this->interrupted_ = true;
  }

  bool transfer_failed() const {
    return this->interrupted_ || this->is_in_loop_state() || this->status_has_warning() || this->is_failed();
  }

  bool begin_photo(const uint8_t *left, const uint8_t *right, int width, int height) {
    if (this->is_in_loop_state() || !this->initialised_ || this->is_failed() || this->renderer_ ||
        !this->buffer_ || !this->grayscale_ || this->row_width_ != Renderer::ROW_BYTES ||
        this->width_ != WIDTH || this->height_ != HEIGHT || this->invert_colors_ ||
        (this->effective_transform_ & ~it8951::TRANSFORM_MIRROR_X) ||
        !left || height != HEIGHT || width != (right ? WIDTH / 2 : WIDTH))
      return false;
    this->render_started_ = millis();
    // Direct buffer writes bypass the driver's coordinate transform used for setup text.
    const bool mirror_x = this->effective_transform_ == it8951::TRANSFORM_MIRROR_X;
    this->renderer_.reset(new (std::nothrow) Renderer(left, right, this->buffer_, HEIGHT, mirror_x));
    if (!this->renderer_) return false;
    this->render_loop_.start();
    return true;
  }

  bool render_next_rows() { return this->renderer_->render_rows(16); }

  bool finish_photo() {
    const bool changed = this->renderer_->changed();
    ESP_LOGI("epaper", "Prepared 4-bit photo in %u ms, pixels changed: %s",
             (unsigned) (millis() - this->render_started_), YESNO(changed));
    this->cancel_photo();
    return changed;
  }

  bool cancel_photo() {
    if (!this->renderer_) return false;
    this->render_loop_.stop();
    this->renderer_.reset();
    return true;
  }

  // A maintenance redraw can send the retained panel bytes unchanged.
  void mark_photo_dirty() {
    this->x_low_ = this->y_low_ = 0;
    this->x_high_ = this->width_;
    this->y_high_ = this->height_;
  }

 private:
  static constexpr int WIDTH = 1872, HEIGHT = 1404;
  using Renderer = GrayscalePhoto<WIDTH>;
  std::unique_ptr<Renderer> renderer_;
  HighFrequencyLoopRequester render_loop_;
  uint32_t render_started_{0};
  bool interrupted_{false};
};

}  // namespace esphome::espframe
#endif
