#pragma once

// S2 sync framework (lib/sync, src/sync): the feature switch.
// 0 (2.6 default, set by the INT merge): a check-in publishes no sync window and
// bobocloud::takeSyncCheckin() always answers false, so nothing ever opens the journal;
// the journal and the SD store are compiled only for their host tests (no firmware caller).
// Turn it on together with a sync executor (S2's next step), never alone.
#ifndef BOBO_SYNC_V1
#define BOBO_SYNC_V1 0
#endif
