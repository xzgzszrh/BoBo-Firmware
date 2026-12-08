#pragma once

namespace voice {
// USB-serial audio bring-up commands, `arg` is the text after "VOICE:":
//   TONE[:hz]   play a 1.5 s sine          LEVEL[:s]  print mic peak/RMS every 250 ms
//   DUMP[:s]    record, then send raw PCM  ECHO[:s]   record, then play it back
//   VOL:n       set volume 0..100          END        release the audio bus
//   KEY:k       store the StepFun API key  ROUTE:n    0 off, 1 Xiaozhi, 2 StepFun
//   START/STOP  run a voice chat session   STATUS     phase and last exchange
//   SAY:text    send text as the user's turn in the running session
void debugCommand(const char* arg);
}  // namespace voice
