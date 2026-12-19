#ifndef WS63_FLASH_PLAN_H
#define WS63_FLASH_PLAN_H

#include "platform/compat.h"
#include "firmware/fwpkg.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WS63_FLASH_PLAN_MAX MAX_PARTITION_CNT
#define WS63_FLASH_NAME_MAX 256u

struct flash_reserved_range {
	uint32_t start;
	uint32_t length;
	uint64_t end;
};

struct flash_plan_item {
	const char *path;
	uint32_t file_offset;
	char name[WS63_FLASH_NAME_MAX];
	uint32_t address;
	uint32_t length;
	uint32_t erase_size;
	uint64_t end;
};

struct flash_plan {
	struct flash_plan_item items[WS63_FLASH_PLAN_MAX];
	struct flash_reserved_range reserved[WS63_FLASH_PLAN_MAX];
	int item_count;
	int reserved_count;
	int chip;
	uint32_t capacity;
};

static inline void flash_plan_init(struct flash_plan *plan)
{
	if (plan)
		memset(plan, 0, sizeof(*plan));
}

static inline int flash_plan_add_reserved(struct flash_plan *plan,
					   uint32_t start, uint32_t length)
{
	struct flash_reserved_range *range;

	if (!plan || length == 0 || plan->reserved_count >= WS63_FLASH_PLAN_MAX)
		return -EINVAL;
	if ((uint64_t)start + length > (uint64_t)UINT32_MAX + 1u)
		return -EOVERFLOW;
	range = &plan->reserved[plan->reserved_count++];
	range->start = start;
	range->length = length;
	range->end = (uint64_t)start + length;
	return 0;
}

/*
 * Add one operation to the write plan. The plan owns the safety checks; the
 * device layer must execute items without reinterpreting a package table.
 */
static inline int flash_plan_add(struct flash_plan *plan, const char *name,
				 const char *path, uint32_t file_offset,
				 uint32_t address, uint32_t length,
				 uint32_t erase_size, int allow_chip_erase,
				 char *error, size_t error_size)
{
	uint64_t end;
	struct flash_plan_item *item;

	if (error && error_size)
		error[0] = '\0';
	if (!plan || !name || !*name || plan->item_count >= WS63_FLASH_PLAN_MAX ||
	    (length == 0 && erase_size != UINT32_MAX))
		return -EINVAL;

	end = (uint64_t)address + length;
	if (erase_size == UINT32_MAX) {
		if (!allow_chip_erase || plan->reserved_count || plan->item_count) {
			if (error && error_size)
				snprintf(error, error_size,
					 "Chip erase requires --allow-chip-erase, no protected "
					 "regions and first position");
			return -EACCES;
		}
		plan->chip = 1;
	} else if (erase_size != 0) {
		if (address % WS63_FLASH_ERASE_ALIGN) {
			if (error && error_size)
				snprintf(error, error_size, "Unaligned erase address: %s", name);
			return -EINVAL;
		}
		if (erase_size > length)
			end = (uint64_t)address + erase_size;
	}
	if (end > (uint64_t)UINT32_MAX + 1u ||
	    (plan->capacity && end > plan->capacity)) {
		if (error && error_size)
			snprintf(error, error_size, "Outside flash capacity: %s", name);
		return -ERANGE;
	}
	for (int i = 0; i < plan->reserved_count + plan->item_count; ++i) {
		uint64_t range_start;
		uint64_t range_end;
		if (i < plan->reserved_count) {
			range_start = plan->reserved[i].start;
			range_end = plan->reserved[i].end;
		} else {
			const struct flash_plan_item *other =
				&plan->items[i - plan->reserved_count];
			range_start = other->address;
			range_end = other->end;
		}
		if (address < range_end && end > range_start) {
			if (error && error_size)
				snprintf(error, error_size, "%s intersects %s range", name,
					 i < plan->reserved_count ? "protected" : "another image");
			return -EEXIST;
		}
	}

	item = &plan->items[plan->item_count++];
	memset(item, 0, sizeof(*item));
	item->path = path;
	item->file_offset = file_offset;
	snprintf(item->name, sizeof(item->name), "%s", name);
	item->address = address;
	item->length = length;
	item->erase_size = erase_size;
	item->end = end;
	return 0;
}

#endif /* WS63_FLASH_PLAN_H */
