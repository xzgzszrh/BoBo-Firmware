// bobo-hal on the host for the comic_cover test: the decoder's periodic yield
// is bobo::os::sleep_ticks(1); like the old vTaskDelay stub it does nothing here.
#include <bobo/os.h>

namespace bobo::os {
void sleep_ticks(Ticks) {}
}  // namespace bobo::os
