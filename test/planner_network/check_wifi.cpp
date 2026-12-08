#include <CrossPointSettings.h>
#include <GfxRenderer.h>
#include <NetworkStartup.h>
#include <WifiCredentialStore.h>

using namespace NetworkStartup;
using R = ConnectResult;

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  GfxRenderer renderer;
  if (test == "connecting") {
    assert(initWifi() == R::Started);  // millis()==0 is not an unset sentinel.
    ticks = 12001;
    assert(initWifi() == R::Connecting);
    WiFi.currentStatus = WL_IDLE_STATUS;  // associated, DHCP still pending
    ticks = 14999;
    assert(initWifi() == R::Connecting && WiFi.begins == 1);
    WiFi.currentStatus = WL_CONNECTED;
    tick();
    assert(initWifi() == R::Connected && WiFi.begins == 1 && !WiFi.reconnect);
  } else if (test == "retry") {
    assert(initWifi() == R::Started);
    WiFi.currentStatus = WL_CONNECT_FAILED;
    ticks = 6000;
    assert(initWifi() == R::Connecting);  // core's first-connect retry may still be live
    ticks = 15000;
    assert(initWifi() == R::Backoff && WiFi.begins == 1);
    ticks = 26999;
    assert(initWifi() == R::Backoff);
    ticks = 27000;
    assert(initWifi() == R::Started && WiFi.begins == 2 && WiFi.stops >= 1);
    assert(logged("attempt expired"));
  } else if (test == "disconnect") {
    WiFi.autoConnect = true;
    assert(initWifi() == R::Connected);
    WiFi.currentStatus = WL_DISCONNECTED;
    tick();
    assert(initWifi() == R::Backoff);
    ticks += 12000;
    assert(initWifi() == R::Connected && WiFi.begins == 2);
  } else if (test == "manual") {
    initWifi();
    beginSelection();
    assert(initWifi() == R::Unavailable);
    assert(connect("replacement-test", "changed-secret") == R::Started);
    assert(WiFi.begins == 2 && WiFi.stops >= 1);
    assert(WiFi.selected == "replacement-test" && WiFi.password == "changed-secret");
    ticks += 1000;
    assert(initWifi() == R::Unavailable && WiFi.begins == 2);
    disconnectStation();
    assert(initWifi() == R::Unavailable);
    endSelection();
    assert(initWifi() == R::Started);
  } else if (test == "ap") {
    assert(setMode(renderer, WIFI_AP));
    assert(initWifi() == R::Unavailable && WiFi.getMode() == WIFI_AP && WiFi.begins == 0);
    ticks = 100000;
    tick();
    assert(WiFi.getMode() == WIFI_AP);
    WiFi.currentMode = WIFI_AP_STA;
    assert(initWifi() == R::Unavailable);
    assert(connect("manual-test", "") == R::Unavailable && WiFi.begins == 0);
    WiFi.currentMode = WIFI_STA;
    WiFi.scan = WIFI_SCAN_RUNNING;
    assert(initWifi() == R::Unavailable && WiFi.begins == 0);
  } else if (test == "failure") {
    WiFi.failMode = true;
    assert(initWifi() == R::Failed && WiFi.begins == 0 && !logged("begin accepted"));
    WiFi.failMode = false;
    ticks += 12000;
    WiFi.beginResult = WL_CONNECT_FAILED;
    assert(initWifi() == R::Failed && WiFi.begins == 1 && logged("begin rejected"));
    assert(!logged("begin accepted"));
    ticks += 12000;
    WiFi.beginResult = WL_DISCONNECTED;
    assert(initWifi() == R::Started);
    WiFi.failDisconnect = true;
    WiFi.failMode = true;
    assert(connect("manual-test", "") == R::Failed && WiFi.begins == 2);
  } else if (test == "shutdown") {
    initWifi();
    shutdown();
    WiFi.currentStatus = WL_CONNECTED;  // delayed status event must not revive a stopped STA
    ticks += 30000;
    tick();
    assert(WiFi.getMode() == WIFI_OFF && WiFi.begins == 1 && !WiFi.reconnect);
    assert(initWifi() == R::Started && WiFi.begins == 2);
  } else if (test == "leases") {
    {
      WifiLease first;
      assert(first.connect() == R::Started);
      {
        WifiLease second;
        assert(second.connect() == R::Connecting);
        shutdown();
      }
      assert(WiFi.getMode() == WIFI_STA);  // no page can tear down another user
    }
    assert(WiFi.getMode() == WIFI_OFF);
    {
      WifiLease first;
      first.connect();
      initWifi();  // legacy owner takes over; lease release must leave its radio alone
    }
    assert(WiFi.getMode() == WIFI_STA);
    shutdown();
    SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
    {
      WifiLease first;
      first.connect();
    }
    assert(WiFi.getMode() == WIFI_STA);
  } else if (test == "wrap") {
    ticks = UINT32_MAX - 500;
    assert(initWifi() == R::Started);
    ticks += 14999;
    assert(initWifi() == R::Connecting);
    ticks += 1;
    assert(initWifi() == R::Backoff);
    ticks += 12000;
    assert(initWifi() == R::Started && WiFi.begins == 2);
  } else {
    assert(false);
  }
  assert(!logged("saved-test") && !logged("replacement-test") && !logged("test-secret") && !logged("changed-secret"));
}
