#include "pi_core/json_util.h"

const char *pi_json_obj_get_string(JsonObject *obj, const char *member)
{
    if (!obj || !json_object_has_member(obj, member))
        return NULL;
    JsonNode *node = json_object_get_member(obj, member);
    if (!node || JSON_NODE_TYPE(node) != JSON_NODE_VALUE)
        return NULL;
    if (json_node_get_value_type(node) != G_TYPE_STRING)
        return NULL;
    return json_node_get_string(node);
}

gboolean pi_json_obj_get_bool(JsonObject *obj, const char *member, gboolean fallback)
{
    if (!obj || !json_object_has_member(obj, member))
        return fallback;
    JsonNode *node = json_object_get_member(obj, member);
    if (!node || JSON_NODE_TYPE(node) != JSON_NODE_VALUE)
        return fallback;
    if (json_node_get_value_type(node) != G_TYPE_BOOLEAN)
        return fallback;
    return json_node_get_boolean(node);
}

gint64 pi_json_obj_get_int(JsonObject *obj, const char *member, gint64 fallback)
{
    if (!obj || !json_object_has_member(obj, member))
        return fallback;
    JsonNode *node = json_object_get_member(obj, member);
    if (!node || JSON_NODE_TYPE(node) != JSON_NODE_VALUE)
        return fallback;
    GType t = json_node_get_value_type(node);
    if (t == G_TYPE_INT64)
        return json_node_get_int(node);
    if (t == G_TYPE_DOUBLE) {
        double d = json_node_get_double(node);
        if (d >= (double)G_MININT64 && d <= (double)G_MAXINT64)
            return (gint64)d;
    }
    return fallback;
}

char *pi_json_object_to_string(JsonObject *obj)
{
    JsonNode *root = json_node_alloc();
    json_node_init_object(root, obj);
    JsonGenerator *gen = json_generator_new();
    json_generator_set_root(gen, root);
    char *text = json_generator_to_data(gen, NULL);
    g_object_unref(gen);
    json_node_free(root);
    return text;
}
