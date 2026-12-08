"""bobo-hal audio + usb codemod: move BoBo's audio service and the USB call sites onto <bobo/audio.h> / <bobo/usb.h>.

usage: python -I scripts/bobo_audio_codemod.py <repo root> [--dry-run] [--report file]

Every edit is an exact text replacement (old block -> new block), applied only when the old block is found
verbatim; a file whose old block is gone and whose new block is present is reported "already done", anything
else "NOT FOUND" (the file is left alone). So a second run changes nothing, and a source that drifted is never
edited half-way. Line endings are preserved (the tree is CRLF on Windows checkouts).

What it changes:
  src/ai/VoiceAudio.h    the link handles (void* rx_/tx_) become bobo::audio::In/Out, the three PCM queues
                         (StreamBufferDef_t*) bobo::audio::Pipe; <bobo/audio_fwd.h> replaces the FreeRTOS forward
                         declaration on the same line (the header keeps its line count: many TUs include it).
  src/ai/VoiceAudio.cpp  the board table (I2S pins, amplifier, kSupported), the I2S setup/teardown, the rx/tx
                         loops' i2s_channel_read/write, the slot conversions (micSample, speakerSample, the echo
                         reference), the pulse counter of countEdges() and every stream buffer call go through
                         bobo::audio; pdMS_TO_TICKS -> bobo::os::ms. The file's own helpers keep their names and
                         signatures (amplifier, countEdges, createPsramStream, deletePsramStream), so the firmware
                         keeps the same functions. The board #includes stay as LDF anchors inside #if 0.
  USB call sites         bobo::storage's USB-drive calls -> bobo::usb (UsbDriveActivity, the four "card is free"
                         checks), usb_serial_jtag_is_connected() -> bobo::usb::hostConnected(CdcConsole) (Camera).
"""
import argparse
import os
import sys

VOICE_CPP = 'src/ai/VoiceAudio.cpp'
VOICE_H = 'src/ai/VoiceAudio.h'

EDITS = []  # (path, label, old, new)


def edit(path, label, old, new):
    EDITS.append((path, label, old, new))


# ---- src/ai/VoiceAudio.h ---------------------------------------------------------------------------------------
# Only the stream buffer's forward: the task handle's one below it goes to bobo::os later.
edit(VOICE_H, 'forward declarations', """struct StreamBufferDef_t;
""", """#include <bobo/audio_fwd.h>
""")
edit(VOICE_H, 'link handles and queues', """  void* rx_ = nullptr;
  void* tx_ = nullptr;
  StreamBufferDef_t* mic_ = nullptr;
  StreamBufferDef_t* speaker_ = nullptr;
  // What the speaker played, sample by sample, for the echo canceller.
  StreamBufferDef_t* ref_ = nullptr;
""", """  bobo::audio::In rx_;
  bobo::audio::Out tx_;
  bobo::audio::Pipe mic_ = nullptr;
  bobo::audio::Pipe speaker_ = nullptr;
  // What the speaker played, sample by sample, for the echo canceller.
  bobo::audio::Pipe ref_ = nullptr;
""")

# ---- src/ai/VoiceAudio.cpp -------------------------------------------------------------------------------------
# Without the <Arduino.h> line above them: a later Arduino cleanup replaced that line with <cstdint>.
edit(VOICE_CPP, 'includes', """#include <Logging.h>
#include <driver/i2s_std.h>
#include <driver/pulse_cnt.h>
#include <bobo/mem.h>
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>
""", """#include <Logging.h>
#include <bobo/audio.h>
#include <bobo/mem.h>
""")
edit(VOICE_CPP, 'board includes -> LDF anchor', """#if FREEINK_DEVICE_METALIO_EINK4
#include <MetalioEInk4Board.h>
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
#include <MetalioPlusBoard.h>
#endif
""", """// LDF anchor, never compiled: PlatformIO's library finder reads #include lines as text (also inside #if 0) and
// finds the board libraries through these two, as before bobo::audio, so the link order stays the same. The
// board's audio (I2S pins, amplifier) is in <bobo/audio.h> (ESP32: lib/bobo-hal/esp32/bobo_backend/audio.h).
#if 0
#include <MetalioEInk4Board.h>
#include <MetalioPlusBoard.h>
#endif
""")
edit(VOICE_CPP, 'board table -> bobo::audio', """struct BusPins {
  int uartRx, uartTx, bclk, ws, dout, din;
};

// Vendor board configs (reference/Metalio-E-INK4*/main/boards/*/config.h).
#if FREEINK_DEVICE_METALIO_EINK4
constexpr bool kSupported = true;
constexpr BusPins kPins{47, 48, 6, 43, 7, 17};
// P0.1 low routes the speaker to the ESP32, P0.4 enables the amplifier.
bool amplifier(bool on) { return freeink::metalio::setAmplifier(on); }
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
constexpr bool kSupported = true;
constexpr BusPins kPins{MPLUS_BT_UART_RX_GPIO, MPLUS_BT_UART_TX_GPIO, MPLUS_I2S_BCLK_GPIO,
                        MPLUS_I2S_WS_GPIO,     MPLUS_I2S_DOUT_GPIO,   MPLUS_I2S_DIN_GPIO};
bool amplifier(bool on) {
  mplus_set_amplifier(on);
  return true;
}
#else
constexpr bool kSupported = false;
constexpr BusPins kPins{-1, -1, -1, -1, -1, -1};
bool amplifier(bool) { return false; }
#endif
""", """// The speaker amplifier (the board's, <bobo/audio.h>).
bool amplifier(bool on) { return bobo::audio::amplifier(on); }

// Link slots per frame (<bobo/audio.h>: the board's link format).
constexpr size_t kSlots = bobo::audio::kSlotsPerFrame;
""")
edit(VOICE_CPP, 'slot conversions -> bobo::audio', """int16_t saturate(int32_t v) { return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : static_cast<int16_t>(v); }

// Vendor bt_audio_codec: left slot >> 12, saturated.
int16_t micSample(int32_t slot) { return saturate(slot >> 12); }

int32_t speakerSample(int16_t s, uint8_t volume) {
  // Vendor squared software gain into the 32-bit slot.
  const int32_t gain = static_cast<int32_t>(volume) * volume * 65536 / 10000;
  return static_cast<int32_t>(static_cast<int64_t>(s) * gain);
}
""", """int16_t saturate(int32_t v) { return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : static_cast<int16_t>(v); }
""")
edit(VOICE_CPP, 'createPsramStream', """StreamBufferHandle_t createPsramStream(size_t bytes) {
  auto* control = static_cast<StaticStreamBuffer_t*>(bobo::mem::alloc(sizeof(StaticStreamBuffer_t), bobo::mem::Psram));
""", """bobo::audio::Pipe createPsramStream(size_t bytes) {
  auto* control =
      static_cast<bobo::audio::PipeControl*>(bobo::mem::alloc(sizeof(bobo::audio::PipeControl), bobo::mem::Psram));
""")
edit(VOICE_CPP, 'createPsramStream (create)', """  return xStreamBufferCreateStatic(bytes + 1, 2, storage, control);
""", """  return bobo::audio::pipe_create_static(bytes + 1, 2, storage, control);
""")
edit(VOICE_CPP, 'deletePsramStream', """void deletePsramStream(StreamBufferHandle_t stream) {
  uint8_t* storage = nullptr;
  StaticStreamBuffer_t* control = nullptr;
  xStreamBufferGetStaticBuffers(stream, &storage, &control);
  vStreamBufferDelete(stream);  // static: only scrubs the control block
""", """void deletePsramStream(bobo::audio::Pipe stream) {
  uint8_t* storage = nullptr;
  bobo::audio::PipeControl* control = nullptr;
  bobo::audio::pipe_static_buffers(stream, &storage, &control);
  bobo::audio::pipe_delete(stream);  // static: only scrubs the control block
""")
edit(VOICE_CPP, 'countEdges -> bobo::audio', """// Edges on `pin` over windowMs (the pulse counter accumulates past its
// 16-bit range). The pin is only read; I2S claims it again in begin().
uint32_t countEdges(const int pin, const uint32_t windowMs) {
  if (pin < 0) return 0;
  pcnt_unit_config_t unitCfg = {};
  unitCfg.low_limit = -1;
  unitCfg.high_limit = 30000;
  unitCfg.flags.accum_count = 1;
  pcnt_unit_handle_t unit = nullptr;
  if (pcnt_new_unit(&unitCfg, &unit) != ESP_OK) return 0;
  pcnt_chan_config_t chanCfg = {};
  chanCfg.edge_gpio_num = pin;
  chanCfg.level_gpio_num = -1;
  pcnt_channel_handle_t chan = nullptr;
  int count = 0;
  if (pcnt_new_channel(unit, &chanCfg, &chan) == ESP_OK &&
      pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD) == ESP_OK &&
      pcnt_unit_add_watch_point(unit, unitCfg.high_limit) == ESP_OK && pcnt_unit_enable(unit) == ESP_OK) {
    pcnt_unit_clear_count(unit);
    pcnt_unit_start(unit);
    delay(windowMs);
    pcnt_unit_get_count(unit, &count);
    pcnt_unit_stop(unit);
    pcnt_unit_disable(unit);
  }
  if (chan) pcnt_del_channel(chan);
  pcnt_del_unit(unit);
  return count > 0 ? static_cast<uint32_t>(count) : 0;
}
""", """// Edges on `pin` over windowMs (<bobo/audio.h>; 0 without a pin). The pin is
// only read; the link claims it again in begin().
uint32_t countEdges(const int pin, const uint32_t windowMs) { return bobo::audio::countEdges(pin, windowMs); }
""")
edit(VOICE_CPP, 'supported', """bool VoiceAudio::supported() { return kSupported; }
""", """bool VoiceAudio::supported() { return bobo::audio::kSupported; }
""")
edit(VOICE_CPP, 'prepare', """  if (!kSupported) return false;
""", """  if (!bobo::audio::kSupported) return false;
""")
edit(VOICE_CPP, 'measureFrameRate', """countEdges(kPins.ws, windowMs)""", """countEdges(bobo::audio::kWordClockPin, windowMs)""")
edit(VOICE_CPP, 'measureBitClock', """countEdges(kPins.bclk, 100)""", """countEdges(bobo::audio::kBitClockPin, 100)""")
edit(VOICE_CPP, 'echo reference prefill', """      xStreamBufferSend(ref_, silence, n * sizeof(int16_t), 0);
""", """      bobo::audio::pipe_send(ref_, silence, n * sizeof(int16_t), 0);
""")
edit(VOICE_CPP, 'begin: open the link', """  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
  // 60 ms of DMA per direction (7.5 KB of internal RAM each): the TLS session
  // and Wi-Fi buffers share the same scarce internal heap during a chat.
  chan.dma_desc_num = 4;
  chan.dma_frame_num = 240;
  chan.auto_clear = true;  // underruns play silence
  i2s_chan_handle_t tx = nullptr;
  i2s_chan_handle_t rx = nullptr;
  if (i2s_new_channel(&chan, &tx, &rx) != ESP_OK) {
    LOG_ERR("VOICE", "i2s_new_channel failed");
    end(purpose);
    return false;
  }
  tx_ = tx;
  rx_ = rx;
  i2s_std_config_t cfg = {};
  cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate_);
  cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
  cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  cfg.gpio_cfg.bclk = static_cast<gpio_num_t>(kPins.bclk);
  cfg.gpio_cfg.ws = static_cast<gpio_num_t>(kPins.ws);
  cfg.gpio_cfg.dout = static_cast<gpio_num_t>(kPins.dout);
  cfg.gpio_cfg.din = static_cast<gpio_num_t>(kPins.din);
  if (i2s_channel_init_std_mode(tx, &cfg) != ESP_OK || i2s_channel_init_std_mode(rx, &cfg) != ESP_OK ||
      i2s_channel_enable(tx) != ESP_OK || i2s_channel_enable(rx) != ESP_OK) {
    LOG_ERR("VOICE", "i2s init failed");
    end(purpose);
    return false;
  }
""", """  // The link at this session's rate, for its route (the backend logs which
  // step failed).
  const auto linkRoute = route == bt::Route::Local ? bobo::audio::Route::Speaker : bobo::audio::Route::Bluetooth;
  if (!bobo::audio::open(rx_, tx_, rate_, linkRoute, media ? bobo::audio::Direction::Play : bobo::audio::Direction::Both)) {
    end(purpose);
    return false;
  }
""")
edit(VOICE_CPP, 'end: close the link', """  auto tx = static_cast<i2s_chan_handle_t>(tx_);
  auto rx = static_cast<i2s_chan_handle_t>(rx_);
  if (tx) {
    i2s_channel_disable(tx);
    i2s_del_channel(tx);
  }
  if (rx) {
    i2s_channel_disable(rx);
    i2s_del_channel(rx);
  }
  tx_ = rx_ = nullptr;
""", """  bobo::audio::close(rx_, tx_);
""")
edit(VOICE_CPP, 'readMic', """  return xStreamBufferReceive(mic_, dst, maxSamples * sizeof(int16_t), pdMS_TO_TICKS(timeoutMs)) / sizeof(int16_t);
""", """  return bobo::audio::pipe_receive(mic_, dst, maxSamples * sizeof(int16_t), bobo::os::ms(timeoutMs)) / sizeof(int16_t);
""")
edit(VOICE_CPP, 'flushMic', """  while (xStreamBufferReceive(mic_, scratch, sizeof(scratch), 0) > 0) {
""", """  while (bobo::audio::pipe_receive(mic_, scratch, sizeof(scratch), 0) > 0) {
""")
edit(VOICE_CPP, 'writeSpeaker', """  return xStreamBufferSend(speaker_, src, samples * sizeof(int16_t), pdMS_TO_TICKS(timeoutMs)) / sizeof(int16_t);
""", """  return bobo::audio::pipe_send(speaker_, src, samples * sizeof(int16_t), bobo::os::ms(timeoutMs)) / sizeof(int16_t);
""")
edit(VOICE_CPP, 'speakerIdle', """  return !speaker_ || (!playing_.load() && xStreamBufferIsEmpty(speaker_) == pdTRUE);
""", """  return !speaker_ || (!playing_.load() && bobo::audio::pipe_empty(speaker_));
""")
edit(VOICE_CPP, 'FrameBuffers', """      : slots(static_cast<int32_t*>(bobo::mem::alloc(kFrame * 2 * sizeof(int32_t), bobo::mem::Psram))),
""", """      : slots(static_cast<bobo::audio::Slot*>(
            bobo::mem::alloc(kFrame * kSlots * sizeof(bobo::audio::Slot), bobo::mem::Psram))),
""")
edit(VOICE_CPP, 'FrameBuffers (member)', """  bool ok() const { return slots && mono; }
  int32_t* slots;
""", """  bool ok() const { return slots && mono; }
  bobo::audio::Slot* slots;
""")
edit(VOICE_CPP, 'rxLoop: handle', """  auto rx = static_cast<i2s_chan_handle_t>(rx_);
""", """  const bobo::audio::In rx = rx_;
""")
edit(VOICE_CPP, 'rxLoop/txLoop: slots', """  int32_t* slots = buf.slots;
""", """  bobo::audio::Slot* slots = buf.slots;
""")
edit(VOICE_CPP, 'rxLoop: read', """    // ESP-IDF takes milliseconds here; a missing module clock times out.
    if (i2s_channel_read(rx, slots, kFrame * 2 * sizeof(int32_t), &got, 100) != ESP_OK || got == 0) continue;
    const size_t frames = got / (2 * sizeof(int32_t));
""", """    // Milliseconds; a missing module clock times out.
    if (!bobo::audio::read(rx, slots, kFrame * kSlots * sizeof(bobo::audio::Slot), &got, 100) || got == 0) continue;
    const size_t frames = got / (kSlots * sizeof(bobo::audio::Slot));
""")
edit(VOICE_CPP, 'rxLoop: mic sample', """      mono[i] = micSample(slots[i * 2]);
""", """      mono[i] = bobo::audio::micSample(slots[i * kSlots]);
""")
edit(VOICE_CPP, 'rxLoop: queue', """      if (capture_) xStreamBufferSend(mic_, mono, frames * sizeof(int16_t), 0);  // drop when full
""", """      if (capture_) bobo::audio::pipe_send(mic_, mono, frames * sizeof(int16_t), 0);  // drop when full
""")
edit(VOICE_CPP, 'rxLoop: echo input', """    for (size_t i = 0; i < frames; ++i) echo.mic[i] = saturate(slots[i * 2] >> (12 + kAecHeadroomBits));
    const size_t refs = xStreamBufferReceive(ref_, echo.ref, frames * sizeof(int16_t), 0) / sizeof(int16_t);
""", """    for (size_t i = 0; i < frames; ++i) echo.mic[i] = bobo::audio::micSample(slots[i * kSlots], kAecHeadroomBits);
    const size_t refs = bobo::audio::pipe_receive(ref_, echo.ref, frames * sizeof(int16_t), 0) / sizeof(int16_t);
""")
edit(VOICE_CPP, 'rxLoop: echo output', """    if (capture_ && n) xStreamBufferSend(mic_, echo.out, n * sizeof(int16_t), 0);
""", """    if (capture_ && n) bobo::audio::pipe_send(mic_, echo.out, n * sizeof(int16_t), 0);
""")
edit(VOICE_CPP, 'txLoop: handle', """  auto tx = static_cast<i2s_chan_handle_t>(tx_);
""", """  const bobo::audio::Out tx = tx_;
""")
edit(VOICE_CPP, 'txLoop: flush', """      while (xStreamBufferReceive(speaker_, mono, kMonoBytes, 0) > 0) {
""", """      while (bobo::audio::pipe_receive(speaker_, mono, kMonoBytes, 0) > 0) {
""")
edit(VOICE_CPP, 'txLoop: dequeue', """    const size_t bytes = xStreamBufferReceive(speaker_, mono, kMonoBytes, aec ? 0 : pdMS_TO_TICKS(20));
""", """    const size_t bytes = bobo::audio::pipe_receive(speaker_, mono, kMonoBytes, aec ? 0 : bobo::os::ms(20));
""")
edit(VOICE_CPP, 'txLoop: speaker sample', """      slots[i * 2] = slots[i * 2 + 1] = speakerSample(mono[i], volume);
""", """      bobo::audio::setFrame(slots + i * kSlots, bobo::audio::speakerSample(mono[i], volume));
""")
edit(VOICE_CPP, 'txLoop: echo reference', """      for (size_t i = 0; i < frames; ++i) ref[i] = saturate(slots[i * 2] >> 16);
      xStreamBufferSend(ref_, ref, frames * sizeof(int16_t), 0);
""", """      for (size_t i = 0; i < frames; ++i) ref[i] = bobo::audio::playedSample(slots[i * kSlots]);
      bobo::audio::pipe_send(ref_, ref, frames * sizeof(int16_t), 0);
""")
edit(VOICE_CPP, 'txLoop: bytes', """    size_t left = frames * 2 * sizeof(int32_t);
""", """    size_t left = frames * kSlots * sizeof(bobo::audio::Slot);
""")
edit(VOICE_CPP, 'txLoop: write', """      const auto rc = i2s_channel_write(tx, p, left, &written, 200);
      p += written;
      left -= written;
      if (rc != ESP_OK || !written) break;
""", """      const bool ok = bobo::audio::write(tx, p, left, &written, 200);
      p += written;
      left -= written;
      if (!ok || !written) break;
""")
edit(VOICE_CPP, 'txLoop: delivered', """      const auto sent = frames - (left + 2 * sizeof(int32_t) - 1) / (2 * sizeof(int32_t));
""", """      const auto sent = frames - (left + kSlots * sizeof(bobo::audio::Slot) - 1) / (kSlots * sizeof(bobo::audio::Slot));
""")

# ---- USB --------------------------------------------------------------------------------------------------------
USB_DRIVE = 'src/activities/network/UsbDriveActivity.cpp'
edit('src/activities/network/UsbDriveActivity.h', 'include', """#include <bobo/storage.h>
""", """#include <bobo/usb.h>
""")
edit('src/activities/network/UsbDriveActivity.h', 'State', """  using State = bobo::storage::UsbDriveState;
""", """  using State = bobo::usb::DriveState;
""")
edit(USB_DRIVE, 'include', """#include <bobo/storage.h>
""", """#include <bobo/storage.h>
#include <bobo/usb.h>
""")
edit(USB_DRIVE, 'begin', """!bobo::storage::beginUsbDrive()""", """!bobo::usb::start(bobo::usb::Function::MassStorageSd)""")
edit(USB_DRIVE, 'end (onExit)', """  if (!restartRequested) bobo::storage::endUsbDrive();
""", """  if (!restartRequested) bobo::usb::stop(bobo::usb::Function::MassStorageSd);
""")
edit(USB_DRIVE, 'state', """bobo::storage::usbDriveState()""", """bobo::usb::driveState()""")
edit(USB_DRIVE, 'suspended', """bobo::storage::usbDriveHostSuspended()""", """bobo::usb::hostSuspended()""")
edit(USB_DRIVE, 'disconnect', """bobo::storage::disconnectUsbDriveHost()""", """bobo::usb::disconnectHost()""")
edit(USB_DRIVE, 'end (restart)', """  bobo::storage::endUsbDrive();
""", """  bobo::usb::stop(bobo::usb::Function::MassStorageSd);
""")
for path, inc_old in (('src/agent/AgentContext.cpp', '#include <bobo/storage.h>\n'),
                      ('src/agent/Secretary.cpp', '#include <bobo/storage.h>\n'),
                      ('src/pet/PetStore.cpp', '#include <bobo/storage.h>\n'),
                      ('src/reading/ReadingStats.cpp', '#include <bobo/storage.h>\n')):
    edit(path, 'include', inc_old, inc_old + '#include <bobo/usb.h>\n')
    edit(path, 'card free',
         'bobo::storage::usbDriveState() == bobo::storage::UsbDriveState::Unsupported',
         'bobo::usb::driveState() == bobo::usb::DriveState::Unsupported')
edit('src/camera/Camera.cpp', 'include', """#include <driver/usb_serial_jtag.h>
""", """#include <bobo/usb.h>
""")
# Only the console check of that line: the clock calls in it move to bobo::time later (bobo_clock_codemod.py).
edit('src/camera/Camera.cpp', 'console wait', """  while (!usb_serial_jtag_is_connected() && """,
     """  while (!bobo::usb::hostConnected(bobo::usb::Function::CdcConsole) && """)
edit('src/camera/Camera.cpp', 'console held', """  if (usb_serial_jtag_is_connected()) return;""",
     """  if (bobo::usb::hostConnected(bobo::usb::Function::CdcConsole)) return;""")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    args = ap.parse_args()
    lines = []
    changed_files = 0
    changes = 0
    problems = 0
    by_file = {}
    for path, label, old, new in EDITS:
        by_file.setdefault(path, []).append((label, old, new))
    for path, edits in by_file.items():
        full = os.path.join(args.root, path)
        with open(full, 'rb') as f:
            raw = f.read().decode('utf-8')
        crlf = '\r\n' in raw
        text = raw.replace('\r\n', '\n')
        before = text
        for label, old, new in edits:
            # Some new blocks contain their old block (an added #include line), one is part of its old block (the
            # helpers left after removing two): done = the new block is there and the old one is not, unless the
            # old one is part of the new one.
            done = new in text and (old in new or old not in text)
            n_old = 0 if done else text.count(old)
            if n_old:
                text = text.replace(old, new)
                changes += n_old
                lines.append(f'{path}: {label}: {n_old} change(s)')
            elif new in text:
                lines.append(f'{path}: {label}: already done')
            else:
                problems += 1
                lines.append(f'{path}: {label}: NOT FOUND')
        if text != before:
            changed_files += 1
            if not args.dry_run:
                out = text.replace('\n', '\r\n') if crlf else text
                with open(full, 'wb') as f:
                    f.write(out.encode('utf-8'))
    lines.append(f'audio_codemod: {changed_files} file(s) changed, {changes} change(s)' +
                 (' (dry run)' if args.dry_run else '') + (f', {problems} NOT FOUND' if problems else ''))
    print('\n'.join(lines))
    if args.report:
        with open(args.report, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
