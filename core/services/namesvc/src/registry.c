#include "registry.h"
#include <string.h>
#include <bharat/uapi/capability/rights.h>
#include <ipc_user.h>

static namesvc_entry_t registry[NAMESVC_MAX_ENTRIES];
static bool registry_initialized = false;

void namesvc_registry_init(void) {
    memset(registry, 0, sizeof(registry));
    registry_initialized = true;
}

static bool is_valid_service_name(const char *name) {
    if (!name || name[0] == '\0') {
        return false;
    }
    size_t len = 0;
    while (len < NAMESVC_MAX_NAME_LEN && name[len] != '\0') {
        len++;
    }
    return len < NAMESVC_MAX_NAME_LEN;
}

static bool same_endpoint(bharat_cap_handle_t own, bharat_cap_handle_t presented) {
    return own <= UINT32_MAX && presented <= UINT32_MAX &&
           ipc_same_object((uint32_t)own, (uint32_t)presented, BH_CAP_RIGHT_ENDPOINT_SEND);
}

/* An endpoint is its own one as long as it exists and the capability was not revoked. It ends with
 * the service that receives from it. */
static bool endpoint_lives(bharat_cap_handle_t endpoint) { return same_endpoint(endpoint, endpoint); }

static void drop_entry(namesvc_entry_t *entry) {
    (void)ipc_endpoint_close((uint32_t)entry->endpoint);
    memset(entry, 0, sizeof(*entry));
}

/* Takes the place of a dead record only if no other is left, as this asks for each one */
static namesvc_entry_t *find_place(void) {
    for (uint32_t i = 0; i < NAMESVC_MAX_ENTRIES; i++) {
        if (!registry[i].in_use) return &registry[i];
    }
    for (uint32_t i = 0; i < NAMESVC_MAX_ENTRIES; i++) {
        if (!endpoint_lives(registry[i].endpoint)) {
            drop_entry(&registry[i]);
            return &registry[i];
        }
    }
    return NULL;
}

int32_t namesvc_registry_add(const char *service_name,
                             bharat_service_id_t sid,
                             uint32_t version,
                             uint32_t flags,
                             bharat_cap_handle_t endpoint,
                             uint64_t owner) {
    if (!registry_initialized) return NAMESVC_STATUS_ERR_NOTFOUND;

    if (!is_valid_service_name(service_name) || endpoint == 0) {
        return NAMESVC_STATUS_ERR_INVAL;
    }
    if (owner == 0U || !endpoint_lives(endpoint)) return NAMESVC_STATUS_ERR_PERM;

    for (uint32_t i = 0; i < NAMESVC_MAX_ENTRIES; i++) {
        /* A lookup takes the newest version, so a name has one owner for all its versions */
        if (registry[i].in_use && (registry[i].version == version || registry[i].owner != owner) &&
            strncmp(registry[i].name, service_name, NAMESVC_MAX_NAME_LEN) == 0) {
            /* A service that was started again has another endpoint, and the old one is gone */
            if (endpoint_lives(registry[i].endpoint)) return NAMESVC_STATUS_ERR_EXISTS;
            drop_entry(&registry[i]);
        }
    }

    namesvc_entry_t *entry = find_place();
    if (!entry) return NAMESVC_STATUS_ERR_NOSPACE;

    strncpy(entry->name, service_name, NAMESVC_MAX_NAME_LEN - 1);
    entry->name[NAMESVC_MAX_NAME_LEN - 1] = '\0';
    entry->endpoint = endpoint;
    entry->service_id = sid;
    entry->version = version;
    entry->flags = flags;
    entry->owner = owner;
    entry->in_use = true;
    return NAMESVC_STATUS_OK;
}

int32_t namesvc_registry_remove(const char *service_name, bharat_cap_handle_t caller_cap,
                                uint64_t owner) {
    if (!registry_initialized) return NAMESVC_STATUS_ERR_NOTFOUND;
    if (!is_valid_service_name(service_name)) return NAMESVC_STATUS_ERR_INVAL;
    if (owner == 0U) return NAMESVC_STATUS_ERR_PERM;

    /* A record of somebody else looks like none */
    bool removed = false;
    for (uint32_t i = 0; i < NAMESVC_MAX_ENTRIES; i++) {
        if (registry[i].in_use && registry[i].owner == owner &&
            strncmp(registry[i].name, service_name, NAMESVC_MAX_NAME_LEN) == 0 &&
            same_endpoint(registry[i].endpoint, caller_cap)) {
            drop_entry(&registry[i]);
            removed = true;
        }
    }
    return removed ? NAMESVC_STATUS_OK : NAMESVC_STATUS_ERR_NOTFOUND;
}

static namesvc_entry_t *find_best(const char *service_name, uint32_t requested_version,
                                  bool exact_version) {
    namesvc_entry_t *best = NULL;
    for (uint32_t i = 0; i < NAMESVC_MAX_ENTRIES; i++) {
        namesvc_entry_t *entry = &registry[i];
        if (!entry->in_use || strncmp(entry->name, service_name, NAMESVC_MAX_NAME_LEN) != 0) continue;
        if (exact_version ? entry->version == requested_version
                          : entry->version >= requested_version &&
                                (!best || entry->version > best->version)) {
            best = entry;
        }
    }
    return best;
}

int32_t namesvc_registry_lookup(const char *service_name,
                                uint32_t requested_version,
                                bool exact_version,
                                bharat_cap_handle_t *out_endpoint,
                                bharat_service_id_t *out_sid,
                                uint32_t *out_version,
                                uint32_t *out_flags) {
    if (!registry_initialized || !out_endpoint) return NAMESVC_STATUS_ERR_NOTFOUND;

    namesvc_entry_t *best;
    while ((best = find_best(service_name, requested_version, exact_version)) != NULL) {
        if (endpoint_lives(best->endpoint)) {
            *out_endpoint = best->endpoint;
            if (out_sid) *out_sid = best->service_id;
            if (out_version) *out_version = best->version;
            if (out_flags) *out_flags = best->flags;
            return NAMESVC_STATUS_OK;
        }
        drop_entry(best); /* and look for an older version */
    }

    return NAMESVC_STATUS_ERR_NOTFOUND;
}
