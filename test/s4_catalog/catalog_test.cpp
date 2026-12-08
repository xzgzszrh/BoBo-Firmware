#include "media/PublicCatalog.h"

#include <cassert>
#include <deque>
#include <iostream>
#include <string>

using namespace media::catalog;
using std::string;
using View = std::string_view;
struct Memory : Store {
  Slot slots[3]{};
  string data[3];
  bool fail = false;
  int writes = 0;
  bool inspect(int i, Slot& s) override { s = slots[i]; return true; }
  int unreadable = -1;
  Read load(int i, JsonDocument& d) override {
    if (i == unreadable) return Read::Error;
    return deserializeJson(d, data[i]) ? Read::Torn : Read::Ok;
  }
  bool write(int i, Slot s, const JsonDocument& d) override {
    if (fail) return false;
    ++writes; slots[i] = s; data[i].clear(); serializeJson(d, data[i]); return true;
  }
};
struct Reply { string since; int status; string body; };
std::deque<Reply> replies;
int fetch(View cursor, JsonDocument& d) {
  assert(!replies.empty()); const auto r = replies.front(); replies.pop_front();
  assert(r.since == cursor); assert(!deserializeJson(d,r.body)); return r.status;
}
string page(string next, string changes, bool more = false) {
  return "{\"next\":\""+next+"\",\"more\":"+(more?"true":"false")+",\"changes\":["+changes+"]}";
}
string put(string id, string title) {
  return "{\"op\":\"put\",\"id\":\"show."+id+"\",\"value\":{\"kind\":\"show\",\"title\":\""+title+"\"}}";
}
int main() {
  const string a(32,'a'), b(32,'b');
  const string a1=a+":1", a2=a+":2", a3=a+":3", b1=b+":1", b2=b+":2";
  for (auto bad : {a+":00", a+":", a+":123&x", a+":9007199254740992", string(31,'a')+":0"}) assert(!validCursor(bad));
  Memory disk; JsonDocument d;
  auto step = [&] { auto result = advance(disk,fetch,d.allocator()); assert(replies.empty()); return result; };
  assert(!latest(disk,d));
  replies.push_back({"",200,page(a1,put("a","first"))}); assert(step()==Step::Published);
  replies.push_back({a1,200,page(a1,"")}); assert(step()==Step::Unchanged && disk.writes==1);
  replies.push_back({a1,200,page(a2,put("a","second"),true)}); assert(step()==Step::Staged);
  assert(latest(disk,d) && d["items"]["show.a"]["title"]=="first");
  replies.push_back({a2,503,"{}"}); assert(step()==Step::Failed);
  const string del=R"({"op":"del","id":"show.a"})";
  disk.fail=true; replies.push_back({a2,200,page(a3,del)}); assert(step()==Step::Failed && disk.writes==2);
  assert(latest(disk,d) && d["cursor"]==a1); disk.fail=false;
  replies.push_back({a2,200,page(a3,del)}); assert(step()==Step::Published);
  assert(latest(disk,d) && d["cursor"]==a3 && d["items"].size()==0);
  const string reset=R"({"error":"media_catalog_reset"})";
  replies={{a3,409,reset},{"",503,"{}"}}; assert(step()==Step::Failed);
  replies={{a3,409,reset},{"",200,page(b1,put("b","new epoch"),true)}}; assert(step()==Step::Staged);
  assert(latest(disk,d) && d["cursor"]==a3);
  const string radio=R"({"id":"radio.b","op":"put","value":{"title":"station","kind":"radio","codec":"aac","url":"https://audio.example.org/live/aac"}})";
  auto badUrl=radio; badUrl.replace(badUrl.find("/live/"),6,"/../");
  const string bad[]={page(b2,put("bad.id","x")), page(b2,put("b","cut\\u0000off")),page(b2,put("c","valid")+","+badUrl),
                      page(b1,radio),page(b2,""),page(a2,radio),page(b1,"",true)};
  for (const auto& p : bad) { replies={{b1,200,p}}; assert(step()==Step::Failed); }
  replies={{b1,200,page(b2,radio)}}; assert(step()==Step::Published);
  assert(latest(disk,d) && d["items"].size()==2 && d["items"]["radio.b"]["codec"]=="aac" && d["cursor"]==b2);
  // Reads may use an older publication, but no write is allowed past an unknown I/O failure.
  int live = 0;
  for (int i = 1; i < 3; ++i) if (disk.slots[i].generation > disk.slots[live].generation) live = i;
  disk.unreadable = live;
  assert(latest(disk,d) && d["cursor"] == a3 && step() == Step::Failed);
  disk.unreadable = -1;
  disk.data[live] = "{}";
  assert(latest(disk,d) && d["cursor"] == a3);
  replies={{b1,200,page(b2,radio)}}; assert(step()==Step::Published);
  assert(latest(disk,d) && d["cursor"]==b2);
  // Reconstruct an authoritative empty epoch, not a 503 missing store.
  replies={{b2,409,reset},{"",200,page(a+":0","")}}; assert(step()==Step::Published);
  assert(latest(disk,d) && d["cursor"]==a+":0" && d["items"].size()==0);
  std::cout << "catalog: pagination / reset / partial failure / tombstones / validation passed\n";
}
