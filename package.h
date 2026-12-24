#ifndef PACKAGE_H
#define PACKAGE_H

/* ==================== 系统容量与货架规格常量 ==================== */
#define MAX_SIZE          1000 /* 优先队列最大容量（待取快递上限） */
#define MAX_SF_SHELVES    3    /* 顺丰独立货架数量：1 ~ 3 号架 */
#define MAX_JD_SHELVES    3    /* 京东独立货架数量：1 ~ 3 号架 */
#define MAX_OTHER_SHELVES 16   /* 其他快递独立货架数量：1 ~ 16 号架 */
#define MAX_SHELVES       16   /* 单家公司最大货架编号上限 */
#define MAX_LAYER         6    /* 每个货架层号：1（最高层） ~ 6（最底层） */
#define MAX_COL        8     /* 小件/加急层(1~4层)每层最大格位：1 ~ 8 */
#define MAX_LARGE_COL  4     /* 大件底层(5~6层)每层最大格位：大件占空间，每层最多放 4 件 */
#define HASH_BUCKETS   257   /* 哈希表桶数（取质数以降低冲突率，装填因子 < 1） */

/* 快递公司类型枚举 */
enum {
    COMPANY_SF    = 1, /* 顺丰 */
    COMPANY_JD    = 2, /* 京东 */
    COMPANY_OTHER = 3  /* 其他快递 */
};

/* 货品功能分区枚举（模拟西邮驿站小件/大件/加急分区，层号 1 最高、6 最低） */
enum {
    ZONE_SMALL  = 1, /* 小件区（普通日用小件，推荐放上中层第 1~4 层） */
    ZONE_LARGE  = 2, /* 大件区（重物/大箱快递，推荐放底层第 5~6 层） */
    ZONE_URGENT = 3  /* 加急专区（药品/证件等加急件，优先出库） */
};

/* ==================== 快递信息结构体 ==================== */
typedef struct {
    char id[24];            /* 快递编号，例如 "XY20261221001" */
    char recipient[32];     /* 收件人姓名（UTF-8，无空格） */
    char phone[16];         /* 收件人手机号 */
    char pickup_code[16];   /* 取件码，例如 "9-4-06" */
    long long arrival_time; /* 到件时间：YYYYMMDDHHMM 整数，越小越早 */
    int is_urgent;          /* 加急标记：1-加急（药品/证件等），0-普通 */
    int zone;               /* 功能分区：1-小件区，2-大件区，3-加急专区 */
    int company;            /* 快递公司：1-顺丰，2-京东，3-其他 */
    int area;               /* 所属公司内独立货架编号：顺丰 1~3、京东 1~3、其他 1~16 */
    int layer;              /* 层号：1（最高层） ~ 6（最底层） */
    int col;                /* 列号：1 ~ 8 */
} Package;

/* ==================== 静态链地址法哈希索引结构体 ==================== */
/*
 * [重点数据结构] 静态双向链表哈希索引（HashIndex）
 * 目的：支持按手机号/姓名以平均 O(1 + r) 复杂度检索所有匹配快递，
 *       且通过静态节点池与双向链表实现 O(1) 插入、O(1) 删除，无 malloc/free 泄漏风险。
 */
typedef struct {
    int heap_idx; /* 该索引节点对应的快递当前在 PriorityQueue.data[] 中的下标 */
    int bucket;   /* 所属哈希桶下标，删除时 O(1) 维护桶头指针 */
    int prev;     /* 同桶双向链表前驱节点下标（-1 表示表头） */
    int next;     /* 同桶双向链表后继节点下标（-1 表示表尾） */
} HashNode;

typedef struct {
    int head[HASH_BUCKETS];   /* 每个哈希桶的链表头节点下标（-1 表示空桶） */
    HashNode nodes[MAX_SIZE]; /* 静态节点池，最多存放 MAX_SIZE 条在库记录 */
    int free_stack[MAX_SIZE]; /* 空闲节点编号栈（用于 O(1) 分配与回收节点） */
    int free_top;             /* 空闲栈顶指针（同时表示当前剩余可用节点数） */
} HashIndex;

/* ==================== 优先队列（数组二叉堆 + 哈希索引）结构体 ==================== */
typedef struct {
    Package data[MAX_SIZE];    /* 用数组存储完全二叉树（下标从 0 开始） */
    int size;                  /* 当前待取快递总数 */
    int urgent_count;          /* 当前加急专区件数（O(1) 实时统计） */
    int large_count;           /* 当前大件区件数（O(1) 实时统计） */
    int small_count;           /* 当前小件区件数（O(1) 实时统计） */
    int phone_node[MAX_SIZE];  /* data[i] 在 phone_index.nodes[] 中对应的节点编号 */
    int name_node[MAX_SIZE];   /* data[i] 在 name_index.nodes[] 中对应的节点编号 */
    HashIndex phone_index;     /* 手机号哈希索引（支持同手机号多件） */
    HashIndex name_index;      /* 收件人姓名哈希索引（支持重名多件） */
} PriorityQueue;

/* ==================== 核心算法与功能函数声明 ==================== */

/*
 * 功能：初始化优先队列及内置的手机号/姓名哈希索引
 * 输入：pq - 指向待初始化优先队列的指针
 * 输出：无
 * 前置条件：pq != NULL
 * 时间复杂度：O(HASH_BUCKETS + MAX_SIZE)   空间复杂度：O(1)
 */
void init_queue(PriorityQueue *pq);

/*
 * [重点算法 1] 比较两件快递的优先级（多关键字比较函数）
 * 输入：a, b - 指向待比较快递的只读指针
 * 输出：若 a 优先级高于 b 返回 1，否则返回 0
 * 前置条件：a != NULL 且 b != NULL
 * 时间复杂度：O(1)   空间复杂度：O(1)
 */
int is_higher_priority(const Package *a, const Package *b);

/*
 * [重点算法 2] 堆的上浮调整（用于插入新元素后维护堆序）
 * 输入：pq - 优先队列指针；idx - 待上浮元素下标
 * 输出：无
 * 前置条件：pq != NULL 且 0 <= idx < pq->size
 * 时间复杂度：O(log n)   空间复杂度：O(1)
 */
void sift_up(PriorityQueue *pq, int idx);

/*
 * [重点算法 3] 堆的下沉调整（用于弹出堆顶后维护堆序）
 * 输入：pq - 优先队列指针；idx - 待下沉元素下标
 * 输出：无
 * 前置条件：pq != NULL 且 0 <= idx < pq->size
 * 时间复杂度：O(log n)   空间复杂度：O(1)
 */
void sift_down(PriorityQueue *pq, int idx);

/*
 * [重点算法 6] 快递入库（插入优先队列并同步写入手机号/姓名哈希索引）
 * 输入：pq - 优先队列指针；p - 待入库的快递信息
 * 输出：1-成功，0-队列已满或指针为空，-1-取件码重复，-2-货架坐标/公司/分区越界
 * 前置条件：pq != NULL
 * 时间复杂度：O(n)（含取件码查重）/ 堆插入 O(log n) + 哈希插入 O(1)
 * 空间复杂度：O(1)
 */
int push(PriorityQueue *pq, Package p);

/*
 * [重点算法 6] 取件出库（弹出队首优先级最高的快递，并同步清理/更新哈希索引）
 * 输入：pq - 优先队列指针；out - 用于接收出库快递的结构体指针
 * 输出：成功返回 1，队列为空或参数非法返回 0
 * 前置条件：pq != NULL 且 out != NULL
 * 时间复杂度：O(log n)（堆下沉 O(log n) + 哈希删除 O(1)）   空间复杂度：O(1)
 */
int pop(PriorityQueue *pq, Package *out);

/*
 * [重点算法 6] 按指定取件码取件出库（支持堆内任意位置删除，并同步维护双哈希索引）
 * 输入：pq - 优先队列指针；code - 目标取件码；out - 接收出库快递的结构体指针（可为 NULL）
 * 输出：找到并成功出库返回 1，未找到或参数非法返回 0
 * 前置条件：pq != NULL 且 code != NULL
 * 时间复杂度：O(n)（顺序定位取件码 O(n) + 哈希删除 O(1) + 堆上浮/下沉 O(log n)）
 * 空间复杂度：O(1)
 */
int remove_by_code(PriorityQueue *pq, const char *code, Package *out);

/*
 * [重点算法 7] 按取件码顺序查找快递位置
 * 输入：pq - 优先队列指针；code - 待查取件码字符串；out - 输出结果指针（可为 NULL）
 * 输出：找到返回 1，未找到返回 0
 * 前置条件：pq != NULL 且 code != NULL
 * 时间复杂度：O(n)   空间复杂度：O(1)
 */
int find_by_code(const PriorityQueue *pq, const char *code, Package *out);

/*
 * [重点算法 7] 按手机号哈希索引查询所有匹配待取快递（支持同手机号多件）
 * 输入：pq - 优先队列指针；phone - 目标手机号；result - 结果数组；capacity - 数组容量
 * 输出：返回写入 result[] 的匹配快递数量（异常参数返回 0）
 * 前置条件：pq != NULL 且 phone != NULL 且 result != NULL 且 capacity > 0
 * 时间复杂度：平均 O(1 + r)（r 为匹配记录数），最坏 O(n)
 * 空间复杂度：O(1)（不含调用方提供的 result 输出数组）
 */
int find_by_phone(const PriorityQueue *pq, const char *phone, Package result[], int capacity);

/*
 * [重点算法 7] 按收件人姓名哈希索引查询所有匹配待取快递（支持重名返回全部匹配项）
 * 输入：pq - 优先队列指针；name - 目标收件人姓名；result - 结果数组；capacity - 数组容量
 * 输出：返回写入 result[] 的匹配快递数量（异常参数返回 0）
 * 前置条件：pq != NULL 且 name != NULL 且 result != NULL 且 capacity > 0
 * 时间复杂度：平均 O(1 + r)（r 为匹配记录数），最坏 O(n)
 * 空间复杂度：O(1)（不含调用方提供的 result 输出数组）
 */
int find_by_name(const PriorityQueue *pq, const char *name, Package result[], int capacity);

/*
 * [重点算法 8] 筛选指定快递公司及货架号的所有待取快递，并按层号、列号升序排列
 * 输入：pq - 优先队列指针；company - 快递公司(1~3)；area - 公司内货架号(顺丰1~3/京东1~3/其他1~16)；result - 输出数组
 * 输出：返回该货架找到的快递总数
 * 前置条件：pq != NULL 且 result != NULL（容量 >= MAX_SIZE）
 * 时间复杂度：O(n + k^2)（n 为总件数，k 为该货架件数，采用插入排序）
 * 空间复杂度：O(k)
 */
int filter_and_sort_by_area(const PriorityQueue *pq, int company, int area, Package result[]);

/*
 * [重点算法 8] 筛选指定功能分区（小件区/大件区/加急专区）的所有待取快递，
 *              并按 (货架号, 层号, 列号) 三关键字升序排列
 * 输入：pq - 优先队列指针；zone - 目标功能分区（1~3）；result - 输出数组
 * 输出：返回该分区找到的快递总数
 * 前置条件：pq != NULL 且 result != NULL（容量 >= MAX_SIZE）
 * 时间复杂度：O(n + k^2)（n 为总件数，k 为该分区件数）
 * 空间复杂度：O(k)
 */
int filter_by_zone(const PriorityQueue *pq, int zone, Package result[]);

#endif /* PACKAGE_H */
