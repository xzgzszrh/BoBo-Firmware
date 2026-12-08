#pragma once

#include "bobo_app.h"

#define MJ_CLIENT_ID "2882303761520251711"
#define MJ_REDIRECT "http://homeassistant.local:8123"
#define MJ_MAX_HOMES 32
#define MJ_MAX_DEVICES 512
#define MJ_MAX_PROPS 40
#define MJ_MAX_ACTIONS 16
#define MJ_MAX_CHOICES 16
#define MJ_TOKEN_CAP 2048
#define MJ_HTTP_CAP (256 * 1024)

typedef struct {
  char id[40], name[96];
} mj_home;
typedef struct {
  char did[80], name[96], urn[192], model[96];
  char home_id[40], room_id[40], room[96];
  bool online;
  bool main_valid, main_bool, main_on;
  int main_siid, main_piid;
  char summary[96];
} mj_device;
typedef struct {
  char value[48], label[72];
} mj_choice;
typedef struct {
  int siid, piid;
  char type[64], service[64], name[96], unit[32], format[24];
  bool readable, writable, is_bool, numeric, valid;
  bool has_range;
  double min, max, step;
  int choice_count;
  mj_choice choices[MJ_MAX_CHOICES];
  char value[128]; /* JSON literal, not an unescaped string. */
} mj_prop;
typedef struct {
  int siid, aiid;
  char type[64], name[96];
  int input_count; /* Only zero-input actions have a UI button. */
} mj_action;
typedef struct {
  char urn[192], name[96];
  int prop_count, action_count;
  bool truncated;
  mj_prop props[MJ_MAX_PROPS];
  mj_action actions[MJ_MAX_ACTIONS];
} mj_spec;
typedef struct {
  char region[4], host[48], device_id[64], oauth_state[41];
  char access_token[MJ_TOKEN_CAP], refresh_token[MJ_TOKEN_CAP];
  char nickname[128], home_id[40], error[256];
  mj_home* homes;
  mj_device* devices;
  int home_count, device_count;
  bool logged_in, cached, truncated;
  mj_spec* spec;
  int selected_device;
} mj_context;
extern mj_context mj;

/* UI callbacks: always refresh before I/O; poll EXIT between bounded work. */
void mj_progress(const char* message);
bool mj_cancelled(void);

bool mj_init(void);
void mj_free(void);
bool mj_set_region(const char* region); /* Signs out before changing region. */
bool mj_prepare_login(char* url, size_t cap);
bool mj_login(const char* code_or_callback); /* Keyboard input: reject a full/truncated 1023-byte buffer. */
/* Raw code from the state-validating host inbox, never a callback URL. */
bool mj_login_code(const char* code);
bool mj_logout(void);
bool mj_cleanup_pending(void);
bool mj_sync(void);
bool mj_select_home(int index);
bool mj_open_device(int index);
bool mj_refresh_device(void);
bool mj_refresh_overview(int start, int count); /* Indices in sorted devices array. */
bool mj_set_property(int index, const char* json_value);
bool mj_run_action(int index);
bool mj_toggle_device(int index);
void mj_build_device_table(void);

/* Shared HTTPS helper. Owns *out on success, caller frees. No raw response logs. */
bool mj_request(const char* path, const char* body, bool auth, char** out);
bool mj_get_url(const char* url, char** out);
bool mj_load_spec(const char* urn, mj_spec* out);
void mj_spec_summary(mj_device* device, const mj_spec* spec);

const char* mj_region_name(const char* region);
void mj_copy(char* out, size_t cap, const char* text);
uint32_t mj_hash(const void* data, size_t len);
void mj_sha1(const void* data, size_t len, char hex[41]);
size_t mj_url_encode(const char* text, char* out, size_t cap);
size_t mj_json_escape(const char* text, char* out, size_t cap);
