#ifndef PI_JSON_UTIL_H
#define PI_JSON_UTIL_H

#include <json-glib/json-glib.h>

/* Safe helpers: all return NULL / default when types don't match. */
const char *pi_json_obj_get_string(JsonObject *obj, const char *member);
gboolean pi_json_obj_get_bool(JsonObject *obj, const char *member, gboolean fallback);
gint64 pi_json_obj_get_int(JsonObject *obj, const char *member, gint64 fallback);

/* Serialize an object as compact JSON without trailing newline. Caller frees. */
char *pi_json_object_to_string(JsonObject *obj);

#endif
