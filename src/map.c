#include "map.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const static int PRIMES[72] = {
	3, 7, 11, 17, 23, 29, 37, 47, 59, 71, 89, 107, 131, 163, 197, 239, 293, 353, 431, 521, 631, 761, 919,
	1103, 1327, 1597, 1931, 2333, 2801, 3371, 4049, 4861, 5839, 7013, 8419, 10103, 12143, 14591,
	17519, 21023, 25229, 30293, 36353, 43627, 52361, 62851, 75431, 90523, 108631, 130363, 156437,
	187751, 225307, 270371, 324449, 389357, 467237, 560689, 672827, 807403, 968897, 1162687, 1395263,
	1674319, 2009191, 2411033, 2893249, 3471899, 4166287, 4999559, 5999471, 7199369 };

typedef struct Entry
{
	size_t _hashCode;
	size_t _next;
} Entry;

static size_t getPrime(size_t cap)
{
	for (size_t i = 0; i < 72; i++)
	{
		if (PRIMES[i] > cap)
		{
			return PRIMES[i];
		}
	}
	return cap;
}

static uint32_t murmur3_32(const void* key, size_t len, uint32_t seed)
{
	const uint8_t* data = key;
	uint32_t h = seed;
	const uint32_t c1 = 0xcc9e2d51, c2 = 0x1b873593;
	// Process 4-byte blocks
	for (size_t i = len >> 2; i; i--, data += 4)
	{
		uint32_t k;
		memcpy(&k, data, 4);
		k *= c1;
		k = (k << 15) | (k >> 17);
		k *= c2;
		h ^= k;
		h = (h << 13) | (h >> 19);
		h = h * 5 + 0xe6546b64;
	}
	// Process tail bytes
	uint32_t k = 0;
	switch (len & 3)
	{
	case 3:
		k ^= data[2] << 16;
	case 2:
		k ^= data[1] << 8;
	case 1:
		k ^= data[0];
		k *= c1;
		k = (k << 15) | (k >> 17);
		k *= c2;
		h ^= k;
	}
	// Final mixing
	h ^= len;
	h ^= h >> 16;
	h *= 0x85ebca6b;
	h ^= h >> 13;
	h *= 0xc2b2ae35;
	h ^= h >> 16;
	return h;
}

static uint64_t murmur3_64(const void* key, size_t len, uint32_t seed)
{
	const uint8_t* data = key;
	uint64_t h1 = seed, h2 = seed;
	const uint64_t c1 = 0x87c37b91114253d5ULL, c2 = 0x4cf5ad432745937fULL;
	// Process 16-byte blocks
	for (size_t i = len >> 4; i; i--, data += 16)
	{
		uint64_t k1, k2;
		memcpy(&k1, data, 8);
		memcpy(&k2, data + 8, 8);
		k1 *= c1;
		k1 = (k1 << 31) | (k1 >> 33);
		k1 *= c2;
		h1 ^= k1;
		h1 = (h1 << 27) | (h1 >> 37);
		h1 += h2;
		h1 = h1 * 5 + 0x52dce729;
		k2 *= c2;
		k2 = (k2 << 33) | (k2 >> 31);
		k2 *= c1;
		h2 ^= k2;
		h2 = (h2 << 31) | (h2 >> 33);
		h2 += h1;
		h2 = h2 * 5 + 0x38495ab5;
	}
	// Process tail (up to 15 bytes)
	uint64_t k1 = 0, k2 = 0;
	switch (len & 15)
	{
	case 15:
		k2 ^= (uint64_t)data[14] << 48;
	case 14:
		k2 ^= (uint64_t)data[13] << 40;
	case 13:
		k2 ^= (uint64_t)data[12] << 32;
	case 12:
		k2 ^= (uint64_t)data[11] << 24;
	case 11:
		k2 ^= (uint64_t)data[10] << 16;
	case 10:
		k2 ^= (uint64_t)data[9] << 8;
	case 9:
		k2 ^= (uint64_t)data[8] << 0;
		k2 *= c2;
		k2 = (k2 << 33) | (k2 >> 31);
		k2 *= c1;
		h2 ^= k2;
	case 8:
		k1 ^= (uint64_t)data[7] << 56;
	case 7:
		k1 ^= (uint64_t)data[6] << 48;
	case 6:
		k1 ^= (uint64_t)data[5] << 40;
	case 5:
		k1 ^= (uint64_t)data[4] << 32;
	case 4:
		k1 ^= (uint64_t)data[3] << 24;
	case 3:
		k1 ^= (uint64_t)data[2] << 16;
	case 2:
		k1 ^= (uint64_t)data[1] << 8;
	case 1:
		k1 ^= (uint64_t)data[0] << 0;
		k1 *= c1;
		k1 = (k1 << 31) | (k1 >> 33);
		k1 *= c2;
		h1 ^= k1;
	}
	h1 ^= len;
	h2 ^= len;
	h1 += h2;
	h2 += h1;
	// Final mix (fmix64)
	h1 ^= h1 >> 33;
	h1 *= 0xff51afd7ed558ccdULL;
	h1 ^= h1 >> 33;
	h1 *= 0xc4ceb9fe1a85ec53ULL;
	h1 ^= h1 >> 33;
	h2 ^= h2 >> 33;
	h2 *= 0xff51afd7ed558ccdULL;
	h2 ^= h2 >> 33;
	h2 *= 0xc4ceb9fe1a85ec53ULL;
	h2 ^= h2 >> 33;
	return h1 ^ h2; // Mix two halves to get 64-bit result
}

static size_t hash(const void* key, size_t len, uint32_t seed)
{
#if defined(__LP64__) || defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
	// 64位平台：使用64位哈希，清除最高位（符号位）
	return (size_t)(murmur3_64(key, len, seed));
#else
	// 32位平台：使用32位哈希，清除最高位
	return (size_t)(murmur3_32(key, len, seed));
#endif
}

static Entry* map_get_entries(Map* _this)
{
	return (Entry*)((char*)(_this + 1));
}

static void* entry_get_key(Map* _this, void* entry)
{

	return ((char*)entry) + _this->_keyOffset;
}

static void* entry_get_value(Map* _this, void* entry)
{

	return ((char*)entry) + _this->_valueOffset;
}

static Entry* entries_get_at(Map* _this, void* entries, size_t index)
{
	char* buf = entries;
	return (Entry*)(buf + index * _this->_entrySize);
}

static size_t* map_get_buckets(Map* _this)
{

	return (size_t*)(((char*)(_this + 1)) + (_this->capacity + 1) * _this->_entrySize);
}

static void entry_set_value(Map* _this, void* entry, void* value)
{
	memcpy(((char*)entry) + _this->_valueOffset, value, _this->_valueSize);
}

static void entry_set_key(Map* _this, void* entry, void* key)
{
	memcpy(((char*)entry) + _this->_keyOffset, key, _this->_keySize);
}

/* 未找到哨兵：有效槽从 0 起编号，0 不能再代表“无”，改用 SIZE_MAX */
#define MAP_NONE ((size_t)-1)

/* 工作槽：entries[capacity]（数组末槽）——宏 map_add/get/try_get/remove 把待查/待插键
 * 暂存于此；_map_add/_map_try_get 把结果槽号+1 写回其 _next 字段带回。
 * 有效 entry 槽 = 0..capacity-1，遍历 for (i = 0; i < map_cap(m); i++) 配合 map_is_entry。
 * 桶数组与槽内 _next 链的指针均存“槽号+1”（0=空/链尾）。 */
static Entry* map_work_entry(Map* _this, void* entries)
{
	return entries_get_at(_this, entries, _this->capacity);
}

static size_t find_entry(Map* _this, void* entries, void* pKey, size_t* pHashCode, size_t* pBucket, size_t* pLast)
{
	size_t hashCode;
	if (_this->_isStrKey)
	{
		char** pStrKey = pKey;
		hashCode = hash(*pStrKey, strlen(*pStrKey), 0);
	}
	else
	{
		hashCode = hash(pKey, _this->_keySize, 0);
	}
	if (!hashCode)
	{
		hashCode = 1;
	}
	size_t bucket = hashCode % _this->capacity;
	//_this->_statistics[bucket]++;
	*pHashCode = hashCode;
	*pBucket = bucket;
	*pLast = 0;
	size_t* buckets = map_get_buckets(_this);
	for (size_t link = buckets[bucket]; link; link = entries_get_at(_this, entries, link - 1)->_next)
	{
		size_t i = link - 1;
		if (entries_get_at(_this, entries, i)->_hashCode == hashCode)
			// Found the element
		{
			if (_this->_isStrKey)
			{
				if (strcmp(*(char**)pKey, *(char**)entry_get_key(_this, entries_get_at(_this, entries, i))) == 0)
				{
					return i;
				}
			}
			else if (memcmp(pKey, entry_get_key(_this, entries_get_at(_this, entries, i)), _this->_keySize) == 0)
			{
				return i;
			}
		}
		*pLast = link;
	}
	return MAP_NONE;
}

static void* map_resize(Map* _this, size_t cap)
{
	cap = getPrime(cap);
	size_t oldCap = _this->capacity;
	size_t entrySize = _this->_entrySize;
	Map* newMap = realloc(_this, sizeof(Map) + (entrySize + sizeof(size_t)) * (cap + 1));
	if (newMap == NULL)
	{
		return _this;
	}
	_this = newMap;
	Entry* entries = map_get_entries(_this);
	/* 工作槽随容量改址：旧末槽(oldCap) → 新末槽(cap)，再把旧末槽清成空数据槽、桶清空 */
	memcpy(entries_get_at(_this, entries, cap), entries_get_at(_this, entries, oldCap), entrySize);
	memset(entries_get_at(_this, entries, oldCap), 0, (cap - oldCap) * entrySize);
	memset((char*)entries + (cap + 1) * entrySize, 0, (cap + 1) * sizeof(size_t));
	_this->capacity = cap;
	if (_this->length)
	{
		// Recalculate hash collision codes
		size_t* buckets = map_get_buckets(_this);
		for (size_t i = 0; i < oldCap; i++)
		{
			Entry* entry = entries_get_at(_this, entries, i);
			if (entry->_hashCode)
			{
				size_t bucket = entry->_hashCode % cap;
				entry->_next = buckets[bucket];
				buckets[bucket] = i + 1;
			}
		}
	}
	return _this;
}

void* _map_make(size_t entrySize, const char* keyType, size_t keyOffset, size_t keySize, size_t valueOffset, size_t valueSize)
{
	size_t cap = getPrime(0);
	size_t allocSize = sizeof(Map) + (entrySize + sizeof(size_t)) * (cap + 1);
	Map* _this = malloc(allocSize);
	if (_this)
	{
		memset(_this, 0, allocSize);
		_this->capacity = cap;
		_this->_entrySize = entrySize;
		_this->_keyOffset = keyOffset;
		_this->_keySize = keySize;
		_this->_valueOffset = valueOffset;
		_this->_valueSize = valueSize;
		_this->_isStrKey = strcmp(keyType, "const char*") == 0 || strcmp(keyType, "const char *") == 0;
		return map_get_entries(_this);
	}
	return NULL;
}

void _map_unmake(void* entries)
{
	Map* _this = (Map*)entries - 1;
	if (_this->_isStrKey)
	{
		for (size_t i = 0; i < _this->capacity; i++)
		{
			Entry* entry = entries_get_at(_this, entries, i);
			char** pStr = entry_get_key(_this, entry);
			if (*pStr)
			{
				free(*pStr);
			}
		}
	}
	free(_this);
}

size_t _map_add(void** pEntries)
{
	Entry* entries = *pEntries;
	Map* _this = (Map*)entries - 1;
	size_t hashCode;
	size_t bucket;
	size_t last;
	size_t index;
	Entry* work = map_work_entry(_this, entries);
	void* pKey = entry_get_key(_this, work);
	size_t findIndex = find_entry(_this, entries, pKey, &hashCode, &bucket, &last);
	if (findIndex != MAP_NONE)
	{
		Entry* entry = entries_get_at(_this, entries, findIndex);
		entry_set_value(_this, entry, entry_get_value(_this, work));
		work->_next = findIndex + 1;
		return findIndex;
	}
	if (_this->_freeIndex < _this->capacity) // Has available index
	{
		index = _this->_freeIndex++;
	}
	else if (_this->_removeList > 0) // Has deleted available index
	{
		index = _this->_removeList - 1;
		_this->_removeList = entries_get_at(_this, entries, index)->_next;
	}
	else // No available index, expand capacity
	{
		_this = map_resize(_this, _this->capacity << 1);
		if (!_this) {
			return 0;
		}
		entries = *pEntries = (void*)(_this + 1);
		work = map_work_entry(_this, entries);
		bucket = hashCode % _this->capacity;
		index = _this->_freeIndex++;
		pKey = entry_get_key(_this, work);
	}

	Entry* entry = entries_get_at(_this, entries, index);
	size_t* buckets = map_get_buckets(_this);
	entry->_next = buckets[bucket];
	entry->_hashCode = hashCode;

	if (_this->_isStrKey)
	{
		char** pStr = entry_get_key(_this, entry);
		char** pKeyStr = pKey;
		if (*pStr)
		{
			free(*pStr);
		}
		*pStr = malloc(strlen(*pKeyStr) + 1);
		strcpy(*pStr, *pKeyStr);
	}
	else
	{
		entry_set_key(_this, entry, pKey);
	}

	buckets[bucket] = index + 1;
	_this->length++;
	work->_next = index + 1;
	return index;
}

size_t _map_try_get(void* entries)
{
	Map* _this = (Map*)entries - 1;
	size_t hashCode;
	size_t bucket;
	size_t last;
	Entry* work = map_work_entry(_this, entries);
	size_t findIndex = find_entry(_this, entries, entry_get_key(_this, work), &hashCode, &bucket, &last);
	work->_next = (findIndex == MAP_NONE) ? 0 : findIndex + 1;
	/* 未命中返回工作槽下标(capacity)，其 value 恒为零值区 */
	return (findIndex == MAP_NONE) ? _this->capacity : findIndex;
}

size_t _map_get(void* entries)
{
	Map* _this = (Map*)entries - 1;
	size_t findIndex = _map_try_get(entries);
	if (findIndex == _this->capacity)
	{
		memset(entry_get_value(_this, map_work_entry(_this, entries)), 0, _this->_valueSize);
	}
	return findIndex;
}

int _map_remove(void* entries)
{
	Map* _this = (Map*)entries - 1;
	size_t hashCode;
	size_t bucket;
	size_t last;
	Entry* work = map_work_entry(_this, entries);
	size_t findIndex = find_entry(_this, entries, entry_get_key(_this, work), &hashCode, &bucket, &last);
	if (findIndex != MAP_NONE)
	{
		Entry* entry = entries_get_at(_this, entries, findIndex);
		if (last == 0)
		{
			size_t* buckets = map_get_buckets(_this);
			buckets[bucket] = entry->_next;
		}
		else
		{
			entries_get_at(_this, entries, last - 1)->_next = entry->_next;
		}
		entry->_hashCode = 0;
		entry->_next = _this->_removeList;
		_this->_removeList = findIndex + 1;
		_this->length--;
		if (_this->_isStrKey)
		{
			char** pStr = entry_get_key(_this, entry);
			if (*pStr)
			{
				free(*pStr);
				*pStr = 0;
			}
		}
		return 1;
	}
	return 0;
}

void _map_clear(void* entries)
{
	Map* _this = (Map*)entries - 1;
	if (_this->length > 0)
	{
		Entry* entries_ = map_get_entries(_this);
		if (_this->_isStrKey)
		{
			for (size_t i = 0; i < _this->capacity; i++)
			{
				Entry* entry = entries_get_at(_this, entries_, i);
				char** pStr = entry_get_key(_this, entry);
				if (*pStr)
				{
					free(*pStr);
					*pStr = 0;
				}
			}
		}
		memset(entries_get_at(_this, entries_, 0), 0, _this->capacity * _this->_entrySize);
		memset(map_get_buckets(_this), 0, (_this->capacity + 1) * sizeof(size_t));
		_this->length = 0;
		_this->_freeIndex = 0;
		_this->_removeList = 0;
	}
}

// 冒烟测试
static void test0()
{
	map(const char*, int)* map1 = map_make(const char*, int);
	map_add(map1, "one", 1);
	map_add(map1, "two", 2);
	int a = map_get(map1, "one");
	if (a != 1)
	{
		printf("map_test error 1 wrong value!\n");
		return;
	}

	if (!map_try_get(map1, "two", &a))
	{
		printf("map_test error 2 wrong value!\n");
		return;
	}
	if (a != 2)
	{
		printf("map_test error 3 wrong value!\n");
		return;
	}

	if (!map_remove(map1, "two"))
	{
		printf("map_test error 4 fail to remove!\n");
		return;
	}

	if (map_get(map1, "two") != 0)
	{
		printf("map_test error 4 wrong value!\n");
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map1, key, i);
	}

	for (int i = 0; i < 1000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		if (i != map_get(map1, key))
		{
			printf("map_test error 5 wrong value!\n");
			return;
		}
	}

	if (map_len(map1) != 1001)
	{
		printf("map_test error 6 wrong length!\n");
		return;
	}

	if (!map_remove(map1, "one"))
	{
		printf("map_test error 7 fail to remove!\n");
		return;
	}

	if (map_remove(map1, "three"))
	{
		printf("map_test error 8 fault to remove!\n");
		return;
	}

	for (int i = 0; i < map_cap(map1); i++)
	{
		if (map_is_entry(map1[i]))
		{
			char key[16];
			sprintf(key, "key%d", map1[i].value);
			if (strcmp(map1[i].key, key) != 0)
			{
				printf("map_test error 9 wrong value!\n");
				return;
			}
		}
	}

	map_clear(map1);

	for (int i = 0; i < 1000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		if (0 != map_get(map1, key))
		{
			printf("map_test error 10 wrong value!\n");
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map1, key, i);
		if (i != map_get(map1, key))
		{
			printf("map_test error 11 wrong value!\n");
			return;
		}
	}

	map_unmake(map1);
	printf("%s passed!\n", __FUNCTION__);
}

typedef struct A
{
	int a;
	int b;
	char c;
} A;

/* 结构体键测试辅助：MSVC 下复合字面量 (A){...} 的 padding 字节是栈残留
 * （2299 实测 a=06 09 00 / b=f2 13 d1），本库键为全字节哈希+memcmp，
 * padding 差异即不同键。memset 零初始化后逐字段赋值，插入/查询两侧
 * 字节才一致——README「结构体键」契约的测试侧落地。 */
#define A_SET(v, _a, _b, _c) do { memset(&(v), 0, sizeof(A)); (v).a = (_a); (v).b = (_b); (v).c = (_c); } while (0)

// make unmake
static void test1()
{

	for (int i = 0; i < 10000; i++)
	{
		map(int, int)* map1 = map_make(int, int);
		map(A, double)* map2 = map_make(A, double);
		map(const char*, A)* map3 = map_make(const char*, A);
		map_unmake(map1);
		map_unmake(map2);
		map_unmake(map3);
		map1 = map_make(int, int);
		map_unmake(map1);
	}
	printf("test1 passed!\n");
}

// add
static void test2()
{

	map(int, int)* map1 = map_make(int, int);
	map_add(map1, 12312, 2);
	if (map_len(map1) != 1)
	{
		printf("test2 error 1 wrong value!\n");
		return;
	}
	if (map_get(map1, 12312) != 2)
	{
		printf("test2 error 2 wrong value!\n");
		return;
	}
	map_add(map1, 12312, 3);
	if (map_len(map1) != 1)
	{
		printf("test2 error 3 wrong value!\n");
		return;
	}
	if (map_get(map1, 12312) != 3)
	{
		printf("test2 error 4 wrong value!\n");
		return;
	}
	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
		if (map_len(map1) != i + 2)
		{
			printf("test2 error 5 wrong value!\n");
			return;
		}
		if (map_get(map1, i) != i)
		{
			printf("test2 error 6 wrong value!\n");
			return;
		}
	}
	map_unmake(map1);

	map(A, double)* map2 = map_make(A, double);
	A a = { 0 };
	A_SET(a, 1, 123, 'a');
	A b = { 0 };
	A_SET(b, 1, 123, 'a');
	A c = { 0 };

	map_add(map2, a, 3.14);
	if (map_len(map2) != 1)
	{
		printf("test2 error 7 wrong value!\n");
		return;
	}

	if (map_get(map2, c) != 0)
	{
		printf("test2 error 8 wrong value!\n");
		return;
	}
	if (map_get(map2, a) != 3.14)
	{
		printf("test2 error 9 wrong value!\n");
		return;
	}
	if (map_get(map2, b) != 3.14)
	{
		printf("test2 error 10 wrong value!\n");
		return;
	}
	map_add(map2, b, 3.16);
	if (map_get(map2, b) != 3.16)
	{
		printf("test2 error 11 wrong value!\n");
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
		if (map_len(map2) != i + 2)
		{
			printf("test2 error 12 wrong value!\n");
			return;
		}
		if (map_get(map2, a) != i)
		{
			printf("test2 error 13 wrong value!\n");
			return;
		}
	}
	map_unmake(map2);

	map(const char*, A)* map3 = map_make(const char*, A);

	map_add(map3, "2233d3d手动", a);

	if (map_len(map3) != 1)
	{
		printf("test2 error 14 wrong value!\n");
		return;
	}
	A d = map_get(map3, "2233d3d手动");
	if (memcmp(&a, &d, sizeof(A)) != 0)
	{
		printf("test2 error 15 wrong value!\n");
		return;
	}

	d = map_get(map3, "2233");
	if (memcmp(&c, &d, sizeof(A)) != 0)
	{
		printf("test2 error 16 wrong value!\n");
		return;
	}
	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
		if (map_len(map3) != i + 2)
		{
			printf("test2 error 17 wrong value!\n");
			return;
		}
		d = map_get(map3, key);
		if (memcmp(&a, &d, sizeof(A)) != 0)
		{
			printf("test2 error 18 wrong value!\n");
			return;
		}
	}

	map_unmake(map3);
	printf("test2 passed!\n");
}

// remove
static void test3()
{

	map(int, int)* map1 = map_make(int, int);
	if (map_remove(map1, 1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map1) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	map_add(map1, 12312, 2);

	if (map_remove(map1, 12112312))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (!map_remove(map1, 12312))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_get(map1, 12312) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map1) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
		if (!map_remove(map1, i))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_get(map1, i) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}
	if (map_len(map1) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
	}

	for (int i = 0; i < 1000; i++)
	{
		if (!map_remove(map1, i))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_get(map1, i) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	if (map_len(map1) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map1);

	map(A, double)* map2 = map_make(A, double);
	A a = { 0 };
	A_SET(a, 1, 123, 'a');
	A b = { 0 };
	A_SET(b, 1, 123, 'a');
	A c = { 0 };

	if (map_remove(map2, a))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map2) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	map_add(map2, a, 2);

	if (map_remove(map2, c))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (!map_remove(map2, a))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map2) != 0)
	{
		printf("test error %d!\n", __LINE__);
		;
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
		if (!map_remove(map2, a))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_get(map2, a) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}
	if (map_len(map2) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		if (!map_remove(map2, a))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_get(map2, a) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	if (map_len(map2) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map2);

	map(const char*, A)* map3 = map_make(const char*, A);

	if (map_remove(map3, "12313"))
	{
		printf("test error %d!\n", __LINE__);
		;
		return;
	}

	if (map_len(map3) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	map_add(map3, "11445", a);

	if (map_remove(map3, "232"))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (!map_remove(map3, "11445"))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map3) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
		if (!map_remove(map3, key))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_get(map3, key).a != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}
	if (map_len(map3) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		if (!map_remove(map3, key))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_get(map3, key).b != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	if (map_len(map3) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map3);
	printf("%s passed!\n", __FUNCTION__);
}

// get/try_get
static void test4()
{
	int a1;
	map(int, int)* map1 = map_make(int, int);

	if (map_get(map1, 12312) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_try_get(map1, 18548541, &a1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		int a1;
		if (map_get(map1, i) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_try_get(map1, i, &a1))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
		if (map_get(map1, i) != i)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (!map_try_get(map1, i, &a1) || a1 != i)
		{

			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 10000; i++)
	{
		map_remove(map1, i);
		if (map_get(map1, i) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_try_get(map1, i, &a1))
		{

			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	map_unmake(map1);

	map(A, double)* map2 = map_make(A, double);
	double d1;
	A a = { 0 };
	A_SET(a, 1, 123, 'a');
	A b = { 0 };
	A_SET(b, 1, 123, 'a');
	A c = { 0 };
	A d = { 0 };

	if (map_get(map2, a) != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_try_get(map2, c, &d1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		double d1;
		if (map_get(map2, a) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_try_get(map2, a, &d1))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
		if (map_get(map2, a) != i)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (!map_try_get(map2, a, &d1) || d1 != i)
		{

			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 10000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_remove(map2, a);
		if (map_get(map2, a) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_try_get(map2, a, &d1))
		{

			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	map_unmake(map2);

	map(const char*, A)* map3 = map_make(const char*, A);

	if (map_get(map3, "a").a != 0)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_try_get(map3, "c", &d))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		double d1;
		char key[16];
		sprintf(key, "key%d", i);
		if (map_get(map3, key).a != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_try_get(map3, key, &d))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
		if (map_get(map3, key).b != i)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (!map_try_get(map3, key, &d) || d.a != i)
		{

			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 10000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_remove(map3, key);
		if (map_get(map3, key).b != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_try_get(map3, key, &d))
		{

			printf("test error %d!\n", __LINE__);
			return;
		}
	}
	map_unmake(map3);
	printf("%s passed!\n", __FUNCTION__);
}

// clear
static void test5()
{

	map(int, int)* map1 = map_make(int, int);

	map_clear(map1);

	if (map_len(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
		map_clear(map1);
		if (map_get(map1, i) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_len(map1))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
	}
	map_clear(map1);
	if (map_len(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 10000; i++)
	{
		map_clear(map1);
	}
	if (map_len(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map1);

	map(A, double)* map2 = map_make(A, double);
	A a = { 0 };
	A_SET(a, 1, 123, 'a');
	A b = { 0 };
	A_SET(b, 1, 123, 'a');
	A c = { 0 };
	A d = { 0 };

	map_clear(map2);

	if (map_len(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
		map_clear(map2);
		if (map_get(map2, a) != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_len(map2))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
	}

	map_clear(map2);
	if (map_len(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 10000; i++)
	{
		map_clear(map2);
	}
	if (map_len(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map2);

	map(const char*, A)* map3 = map_make(const char*, A);

	map_clear(map3);

	if (map_len(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
		map_clear(map3);
		if (map_get(map3, key).b != 0)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_len(map3))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}

	map_clear(map3);
	if (map_len(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 10000; i++)
	{
		map_clear(map3);
	}
	if (map_len(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map3);
	printf("%s passed!\n", __FUNCTION__);
}

// len/cap
static void test6()
{
	map(int, int)* map1 = map_make(int, int);
	if (map_len(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map1) > map_cap(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);

		if (map_len(map1) != i + 1)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_len(map1) > map_cap(map1))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
	}

	if (map_len(map1) != 1000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map1) > map_cap(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 1000; i < 2000; i++)
	{
		map_add(map1, i, i);
	}
	if (map_len(map1) != 2000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map1) > map_cap(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		map_remove(map1, i);
	}

	if (map_len(map1) != 1000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	map_clear(map1);

	if (map_len(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 10000; i++)
	{
		map_add(map1, i, i);
	}
	if (map_len(map1) != 10000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map1) > map_cap(map1))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map1);

	map(A, double)* map2 = map_make(A, double);
	A a = { 0 };
	A_SET(a, 1, 123, 'a');
	A b = { 0 };
	A_SET(b, 1, 123, 'a');
	A c = { 0 };
	A d = { 0 };

	if (map_len(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map2) > map_cap(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);

		if (map_len(map2) != i + 1)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_len(map2) > map_cap(map2))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
	}

	if (map_len(map2) != 1000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map2) > map_cap(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 1000; i < 2000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
	}
	if (map_len(map2) != 2000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map2) > map_cap(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_remove(map2, a);
	}

	if (map_len(map2) != 1000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	map_clear(map2);

	if (map_len(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 10000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		map_add(map2, a, i);
	}
	if (map_len(map2) != 10000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map2) > map_cap(map2))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map2);

	map(const char*, A)* map3 = map_make(const char*, A);

	if (map_len(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	if (map_len(map3) > map_cap(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);

		map_add(map3, key, a);

		if (map_len(map3) != i + 1)
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
		if (map_len(map3) > map_cap(map3))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}

	if (map_len(map3) != 1000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map3) > map_cap(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 1000; i < 2000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}
	if (map_len(map3) != 2000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map3) > map_cap(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_remove(map3, key);
	}

	if (map_len(map3) != 1000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	map_clear(map3);

	if (map_len(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	for (int i = 0; i < 10000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}
	if (map_len(map3) != 10000)
	{
		printf("test error %d!\n", __LINE__);
		return;
	}
	if (map_len(map3) > map_cap(map3))
	{
		printf("test error %d!\n", __LINE__);
		return;
	}

	map_unmake(map3);
	printf("%s passed!\n", __FUNCTION__);
}

// for
static void test7()
{

	map(int, int)* map1 = map_make(int, int);

	for (int i = 0; i < map_cap(map1); i++)
	{
		if (map_is_entry(map1[i]))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		map_add(map1, i, i);
	}

	for (int i = 0; i < map_cap(map1); i++)
	{
		if (map_is_entry(map1[i]))
		{

			if (map1[i].key != i || map1[i].value != i)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
		}
	}

	for (int i = 0; i < 500; i++)
	{
		map_remove(map1, i);
	}

	for (int i = 0; i < map_cap(map1); i++)
	{
		if (map_is_entry(map1[i]))
		{
			if (map1[i].key != map1[i].value)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
			if (map1[i].key < 500 || map1[i].key > 1000)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
		}
	}

	map_clear(map1);
	for (int i = 0; i < map_cap(map1); i++)
	{
		if (map_is_entry(map1[i]))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}


	map_unmake(map1);

	map(A, double)* map2 = map_make(A, double);
	A a = { 0 };
	A_SET(a, 1, 123, 'a');
	A b = { 0 };
	A_SET(b, 1, 123, 'a');
	A c = { 0 };
	A d = { 0 };

	for (int i = 0; i < map_cap(map2); i++)
	{
		if (map_is_entry(map2[i]))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);

		map_add(map2, a, i);
	}

	for (int i = 0; i < map_cap(map2); i++)
	{
		if (map_is_entry(map2[i]))
		{

			if (map2[i].key.a != i || map2[i].value != i)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
		}
	}

	for (int i = 0; i < 500; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);

		map_remove(map2, a);
	}

	for (int i = 0; i < map_cap(map2); i++)
	{
		if (map_is_entry(map2[i]))
		{
			if (map2[i].key.b != map2[i].value)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
			if (map2[i].key.a < 500 || map2[i].key.b > 1000)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
		}
	}

	map_clear(map2);
	for (int i = 0; i < map_cap(map2); i++)
	{
		if (map_is_entry(map2[i]))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}



	map_unmake(map2);

	map(const char*, A)* map3 = map_make(const char*, A);



	for (int i = 0; i < map_cap(map3); i++)
	{
		if (map_is_entry(map3[i]))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	for (int i = 0; i < 1000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}

	for (int i = 0; i < map_cap(map3); i++)
	{
		if (map_is_entry(map3[i]))
		{
			char key[16];
			sprintf(key, "key%d", i);
			if (strcmp(map3[i].key, key) != 0) {
				printf("test error %d!\n", __LINE__);
				return;

			}
			if (map3[i].value.a != i)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
		}
	}

	for (int i = 0; i < 500; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_remove(map3, key);
	}

	for (int i = 0; i < map_cap(map3); i++)
	{
		if (map_is_entry(map3[i]))
		{
			char key[16];
			sprintf(key, "key%d", map3[i].value.a);
			if (strcmp(map3[i].key, key) != 0) {
				printf("test error %d!\n", __LINE__);
				return;

			}
			if (map3[i].value.a < 500 || map3[i].value.b > 1000)
			{
				printf("test error %d!\n", __LINE__);
				return;
			}
		}
	}

	map_clear(map3);
	for (int i = 0; i < map_cap(map3); i++)
	{
		if (map_is_entry(map3[i]))
		{
			printf("test error %d!\n", __LINE__);
			return;
		}
	}

	map_unmake(map3);
	printf("%s passed!\n", __FUNCTION__);
}

#include "codetime.h"

// performace
static void test8()
{

	RangeCodeTime rct;
	map(int, int)* map1 = map_make(int, int);
	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map(int, int)* map1 = map_make(int, int);
		map_unmake(map1);
	}
	rangeCodeTime_end(&rct, "map(int,int) make and unmake 100000:   ");

	// 消除动态增长的误差,先把容量拉到不需要再申请内存。
	for (int i = 0; i < 100000; i++)
	{
		map_add(map1, i, i);
	}
	map_clear(map1);

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map_add(map1, i, i);
	}
	rangeCodeTime_end(&rct, "map(int,int) add not exists 100000:    ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map_add(map1, i, i);
	}
	rangeCodeTime_end(&rct, "map(int,int) add exists 100000:        ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map_get(map1, i);
	}
	rangeCodeTime_end(&rct, "map(int,int) get exists 100000:        ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 100000; i < 200000; i++)
	{
		map_get(map1, i);
	}
	rangeCodeTime_end(&rct, "map(int,int) get not exists 100000:    ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		int a;
		map_try_get(map1, i, &a);
	}
	rangeCodeTime_end(&rct, "map(int,int) try get exists 100000:    ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 100000; i < 200000; i++)
	{
		int a;
		map_try_get(map1, i, &a);
	}
	rangeCodeTime_end(&rct, "map(int,int) try get not exists 100000:");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 100000; i < 200000; i++)
	{
		map_remove(map1, i);
	}
	rangeCodeTime_end(&rct, "map(int,int) remove not exists 100000: ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map_remove(map1, i);
	}
	rangeCodeTime_end(&rct, "map(int,int) remove exists 100000:     ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map_clear(map1);
	}
	rangeCodeTime_end(&rct, "map(int,int) clear 100000:             ");

	map_unmake(map1);

	map(const char*, A)* map3 = map_make(const char*, A);

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map(const char*, A)* map3 = map_make(const char*, A);
		map_unmake(map3);
	}
	rangeCodeTime_end(&rct, "map(str, A ) make and unmake 100000:   ");

	// 消除动态增长的误差,先把容量拉到不需要再申请内存。
	for (int i = 0; i < 100000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", a.a);
		map_add(map3, key, a);
	}
	map_clear(map3);

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}
	rangeCodeTime_end(&rct, "map(str, A ) add not exists 100000:    ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		A a = { 0 };
		A_SET(a, i, i, i);
		char key[16];
		sprintf(key, "key%d", i);
		map_add(map3, key, a);
	}
	rangeCodeTime_end(&rct, "map(str, A ) add exists 100000:        ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_get(map3, key);
	}
	rangeCodeTime_end(&rct, "map(str, A ) get exists 100000:        ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 100000; i < 200000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_get(map3, key);
	}
	rangeCodeTime_end(&rct, "map(str, A ) get not exists 100000:    ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_get(map3, key);
		A a;
		map_try_get(map3, key, &a);
	}
	rangeCodeTime_end(&rct, "map(str, A ) try get exists 100000:    ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 100000; i < 200000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_get(map3, key);
		A a;
		map_try_get(map3, key, &a);
	}
	rangeCodeTime_end(&rct, "map(str, A ) try get not exists 100000:");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 100000; i < 200000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_remove(map3, key);
	}
	rangeCodeTime_end(&rct, "map(str, A ) remove not exists 100000: ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		char key[16];
		sprintf(key, "key%d", i);
		map_remove(map3, key);
	}
	rangeCodeTime_end(&rct, "map(str, A ) remove exists 100000:     ");

	rangeCodeTime_reset(&rct);
	rangeCodeTime_begin(&rct);
	for (int i = 0; i < 100000; i++)
	{
		map_clear(map3);
	}
	rangeCodeTime_end(&rct, "map(str, A ) clear 100000:             ");

	map_unmake(map3);
}

void map_test()
{


	test0();
	test1();
	test2();
	test3();
	test4();
	test5();
	test6();
	test7();
	test8();

}