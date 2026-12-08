#include "apps/WeReadInstall.h"
#include <cassert>
int main() {
  weread::migrateInstall(); weread::refreshInstalled();
  assert(!weread::installed() && !weread::validPackageAt("/stage") && !weread::uninstall());
  assert(!weread::removalPending() && !weread::bundledAppJson() && weread::bundledSize() == 0 &&
         !weread::stageBundled("/stage"));
}
