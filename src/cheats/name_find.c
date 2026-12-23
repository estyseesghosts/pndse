#include "cheats/names.h"

#include <string.h>

int kj_name_find(const kj_name_table *table, const char *name) {
    size_t low = 0;
    size_t high = table->count;

    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        const int order = strcmp(name, table->names[middle].name);
        if (order == 0) {
            return table->names[middle].number;
        }
        if (order < 0) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return -1;
}

const char *kj_name_of(const kj_name_table *table, int number) {
    for (size_t i = 0; i < table->count; ++i) {
        if (table->names[i].number == number) {
            return table->names[i].name;
        }
    }
    return NULL;
}
