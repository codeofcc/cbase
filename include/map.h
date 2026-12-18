#ifndef MAP_H
#define MAP_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 字典，基于散列表，实现参考C#的Dictionary
 * @author xin 2019.4.3
 * @note 修改记录:
 * - 重新定义头文件   2020.6.9
 * - 添加了ptr方法key值的拷贝  2020.6.28
 * - 重构了以支持泛型实现  2021.5.23
 * - 重新定义了接口，完全支持泛型。 2026.6.12
 * @note 用法见map_test
 */

#include <stdint.h>
#include <stddef.h>
#include "collection.h"

typedef struct Map
{
	size_t _entrySize;
	size_t _keyOffset;
	size_t _keySize;
	size_t _valueOffset;
	size_t _valueSize;
	size_t _freeIndex;
	size_t _removeList;
	size_t _isStrKey;
	size_t length;   /* 公共头字段（见 collection.h）：须排在 header 末尾，length 在 capacity 前，紧邻数据 */
	size_t capacity; /* 公共头字段：header 最后 16 字节 = {length, capacity}，供通用宏 len()/cap() 定位 */
} Map;

/**
 * @brief 字典类型
 * @param key_type 键类型
 * @param value_type 值类型
 * @note 用法是定义变量：map(int, int) * map1; 必须是指针,可以通过下标访问entries，结合map_cap、map_is_entry和for可以遍历map。
 * @note 结构体键必须全字节确定（memset 零初始化后逐字段赋值，插入/查询两侧统一）：全字节哈希+memcmp 会把 padding 字节差异当成不同键，复合字面量在 MSVC 下 padding 是栈残留（详见 README 注意事项）。
 */
#define map(key_type, value_type) struct { size_t _hashCode;size_t _next;key_type key; value_type value; }

/**
 * @brief 创建字典
 * @param key_type 键类型，当键类型是const char *时则作为字符串。
 * @param value_type 值类型
 * @return 字典对象指针，如果申请内存失败则返回NULL
 */
#define map_make(key_type,value_type) _map_make(sizeof(map(key_type, value_type)),#key_type,offsetof(map(key_type, value_type), key),sizeof(key_type), offsetof(map(key_type, value_type), value),sizeof(value_type))

/**
 * @brief 销毁字典
 * @param map 字典指针
 */
#define map_unmake(map) _map_unmake(map)

/**
 * @brief 字典长度
 * @param map 字典指针
 * @return 字典长度
 * @note  等价通用宏 len(map)
 */
#define map_len(map) len(map)

/**
 * @brief 字典容量
 * @param map 字典指针
 * @return 字典容量（最大元素数）
 * @note  等价通用宏 cap(map)；有效 entry 槽位下标是 0..cap(map)-1；下标 == cap(map) 的末槽是宏用工作槽（暂存待查/待插键），_hashCode 恒 0，不是数据槽。
 *       遍历写法：for (size_t i = 0; i < cap(m); i++) if (map_is_entry(m[i])) { ... }
 */
#define map_cap(map) cap(map)

/**
 * @brief 工作槽：数组末槽 entries[capacity]；宏把待查/待插键写进它的 key，_map_add/_map_try_get 把结果槽位下标+1 写进它的 _next
 */
#define _map_work(map) (map[map_cap(map)])

/**
 * @brief 添加元素
 * @param map 字典指针
 * @param k 键
 * @param v 值
 * @return 非0成功（返回值=槽位下标+1），0失败，通常不会失败，只有申请内存失败才返回失败。
 */
#define map_add(map,k,v) (_map_work(map).key=k,_map_add((void**)(&(map))),map[_map_work(map)._next-1].value=v,_map_work(map)._next)

/**
 * @brief 获取元素
 * @param map 字典指针
 * @param k 键
 * @return 值，查找失败则返回内存为0的值
 */
#define map_get(map,k) (_map_work(map).key=k,map[_map_get(map)].value)

/**
 * @brief 尝试获取元素
 * @param map 字典指针
 * @param k 键
 * @param v [out]值变量的指针
 * @return 非0成功，0失败（失败时 *v 被写为全零值）
 */
#define map_try_get(map,k,v) (_map_work(map).key=k,*(v)=map[_map_try_get(map)].value,_map_work(map)._next)

/**
 * @brief 移除元素
 * @param map 字典指针
 * @param k 键
 * @return 非0成功，0失败
 */
#define map_remove(map,k) (_map_work(map).key=k,_map_remove(map))

/**
 * @brief 清空字典
 * @param map 字典指针
 */
#define map_clear(map) _map_clear(map)

/**
 * @brief 是否是元素
 * @param map 字典的entry，通过map[下标]获取，用于遍历字典
 */
#define map_is_entry(map) map._hashCode

void *_map_make(size_t entrySize,const char*keyType,size_t keyOffset,size_t keySize,size_t  valueOffset,size_t valueSize);
void _map_unmake(void *entries);
size_t _map_add(void **pEntries);
size_t _map_get(void *entries);
size_t _map_try_get(void *entries);
int _map_remove(void *entries);
void _map_clear(void *entries);
void map_test();

#ifdef __cplusplus
}
#endif
#endif