#ifndef BIGINT_H
#define BIGINT_H

#ifdef __cplusplus
extern "C" {
#endif
#include <stdint.h>
#include <stddef.h>

/**
 * @brief 高精度无符号大整数（bigint）
 * @author xin 2026.12.10
 * @note 修改记录:
 * - 初始化版本  2026.12.10（源自 CMakeCalProject 高精度计算，入库适配）
 * @note 存储模型：uint32_t limb 数组，little-endian（limbs[0] 为最低位），
 *       len==0 表示 0，基数 2^32。原版 10^9 系列为字符串转换的内部实现手段，不对外暴露。
 * @note 无符号：不支持负数。sub 系前置条件 a>=b（与原版契约一致，违反结果未定义），
 *       调用方可先 bigint_compare 自行判断；div 的 a<b 情形合法（商 0 余 a）。
 * @note 零分配契约：limb 缓冲全部由调用方提供（栈上定长或堆上均可），结构体不拥有
 *       缓冲，本模块内部不做任何 malloc/free，运算工作区从 q 缓冲尾部借用。
 * @note 安全性（相对原版裸数组的升级）：所有运算先做容量校验，结果超容量返回
 *       BIGINT_ERANGE，绝不越界写，且此时目标缓冲内容保持调用前的原值。
 * @note 容量公式速查（len 均指运算前有效 limb 数，m=max(len_a,len_b)）：
 *       load_uint    a.cap >= 2
 *       load_str     a.cap >= strlen(s)/9 + 2
 *       to_str       buf.cap >= len*19 + 16
 *       add          c.cap >= m+1
 *       sub          c.cap >= len_a
 *       mul          c.cap >= len_a+len_b（c 不得与 a/b 同缓冲）
 *       mul_assign   a.cap >= 2*len_a + len_b + 1（借 a 尾部做临时）
 *       div          见 bigint_div 注释（工作区借 q 尾部，分 mod 非 NULL/NULL 两档）
 */

/** @brief 错误码：0=成功（与 thread.h 口径一致） */
#define BIGINT_OK        0   /**< 成功 */
#define BIGINT_ERANGE    1   /**< 结果超出缓冲容量（目标缓冲保持原值） */
#define BIGINT_EDIVZERO  2   /**< 除数为 0 */
#define BIGINT_EINVAL    3   /**< load_str 参数为空串或含非数字字符 */

/**
 * @brief 高精度数结构体
 * @note 不拥有 limbs 所有权；len/cap 均以 uint32_t 个数为单位
 */
typedef struct bigint {
    uint32_t *limbs;        /**< limb 缓冲（外部提供） */
    int       len;          /**< 有效 limb 数，0 表示零 */
    int       cap;          /**< 缓冲容量（uint32_t 个数） */
} bigint;

/** @brief 按期望十进制位数估算所需容量（limb 个数，含余量） */
#define BIGINT_CAP_DEC(digits) ((int)((digits) / 9 + 2))

/**
 * @brief 创建 bigint（绑定外部缓冲）
 * @param buf limb 缓冲首地址（外部提供，生命周期须覆盖使用期）
 * @param cap 缓冲容量（uint32_t 个数）
 * @return 初始化为 0 的 bigint 值
 * @note 无堆分配，不需要 unmake
 */
bigint bigint_make(uint32_t *buf, int cap);

/* ---------------- 装载 / 输出 ---------------- */

/**
 * @brief 通过无符号 64 位整型初始化
 * @param a 目标（a.cap >= 2）
 * @param v 任意 uint64_t 值（0 合法）
 * @return BIGINT_OK / BIGINT_ERANGE
 */
int bigint_load_uint(bigint *a, uint64_t v);

/**
 * @brief 通过十进制字符串初始化
 * @param a 目标（a.cap >= strlen(s)/9 + 2）
 * @param s 十进制字符串，非空且仅含 '0'-'9'，前导 0 合法
 * @return BIGINT_OK / BIGINT_EINVAL / BIGINT_ERANGE
 * @note 复杂度 O(len(s) * 结果limb数)，与原版逐块乘加一致
 */
int bigint_load_str(bigint *a, const char *s);

/**
 * @brief 输出十进制字符串
 * @param a 源
 * @param buf 输出缓冲（外部提供，cap >= len*19 + 16；尾段被借用为对齐工作区）
 * @param cap buf 容量（含 '\0'，字节）
 * @return BIGINT_OK / BIGINT_ERANGE（cap 不足，buf 内容保持原值）
 * @note 0 输出 "0"；复杂度 O(len^2)（除以 10^9 逐块取余，零额外分配）
 */
int bigint_to_str(const bigint *a, char *buf, int cap);

/* ---------------- 比较 / 复制 ---------------- */

/**
 * @brief 比较大小
 * @return 1: a>b  0: a==b  -1: a<b
 */
int bigint_compare(const bigint *a, const bigint *b);

/** @brief 判断是否为零 */
int bigint_is_zero(const bigint *a);

/**
 * @brief 复制
 * @return BIGINT_OK / BIGINT_ERANGE（b 容量 < a.len）
 */
int bigint_copy(const bigint *a, bigint *b);

/* ---------------- 四则运算 ---------------- */

/** @brief 加法 c = a + b（c.cap >= m+1；c 可与 a 或 b 同缓冲） */
int bigint_add(const bigint *a, const bigint *b, bigint *c);

/** @brief 加等于 a += b（a.cap >= m+1） */
int bigint_add_assign(bigint *a, const bigint *b);

/** @brief 减法 c = a - b（前置条件 a>=b；c.cap >= len_a；c 可与 a 同缓冲） */
int bigint_sub(const bigint *a, const bigint *b, bigint *c);

/** @brief 减等于 a -= b（前置条件 a>=b） */
int bigint_sub_assign(bigint *a, const bigint *b);

/** @brief 乘法 c = a * b（c.cap >= len_a+len_b；c 不得与 a/b 同缓冲） */
int bigint_mul(const bigint *a, const bigint *b, bigint *c);

/** @brief 乘等于 a *= b（a.cap >= 2*len_a + len_b + 1，借 a 尾部做临时） */
int bigint_mul_assign(bigint *a, const bigint *b);

/**
 * @brief 除法 q = a / b，mod = a % b（a<b 合法：商 0 余 a）
 * @param b 除数，为 0 返回 BIGINT_EDIVZERO
 * @param q 商，兼作内部工作区（借 q 尾部）：
 *          mod 非 NULL：q.cap >= 2*len_a + 2*len_b + 5
 *          mod 为 NULL：q.cap >= 3*len_a + 2*len_b + 6
 * @param mod 余数（mod.cap >= len_a），可为 NULL；不得与 q 或 a 同结构体
 * @return BIGINT_OK / BIGINT_EDIVZERO / BIGINT_ERANGE
 * @note 试商采用二分（每商位 O(log 2^32) 步收敛；原版估倍数策略在 D 顶 limb
 *       接近 2^32 时退化为单步减，main 亦未验证过 div 路径，故改为等价正确的二分）
 */
int bigint_div(const bigint *a, const bigint *b, bigint *q, bigint *mod);

/** @brief 除等于 a /= b，mod = a % b（可为 NULL，不得与 a 同结构体；容量公式同 div 代入 q=a） */
int bigint_div_assign(bigint *a, const bigint *b, bigint *mod);

#ifdef __cplusplus
}
#endif
#endif
