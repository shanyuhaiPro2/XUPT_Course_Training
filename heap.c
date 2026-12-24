#include <stdio.h>
#include <string.h>
#include "package.h"

/* ============================================================================
 * [重点算法 4] 静态拉链法哈希索引（字符串哈希 + 双向链表桶 + 静态节点池）
 * ============================================================================ */

/*
 * 功能：计算字符串的哈希桶下标（DJB2 算法）
 * 说明：对每个字节强制转换为 unsigned char，避免 UTF-8 中文高字节在有符号 char
 *       平台上变成负数，从而防止取模产生非法下标。
 * 输入：str - 以 '\0' 结尾的字符串
 * 输出：范围在 [0, HASH_BUCKETS - 1] 内的哈希桶下标
 * 前置条件：str != NULL
 * 时间复杂度：O(L)（L 为字符串长度）   空间复杂度：O(1)
 */
static int hash_str(const char *str) {
    unsigned int h = 5381U;
    while (*str != '\0') {
        h = ((h << 5) + h) + (unsigned char)(*str); /* 等价于 h * 33 + c */
        str++;
    }
    return (int)(h % HASH_BUCKETS);
}

/*
 * 功能：初始化静态哈希索引（清空所有桶，并将全部节点压入空闲栈）
 * 输入：idx - 指向哈希索引的指针
 * 输出：无
 * 前置条件：idx != NULL
 * 时间复杂度：O(HASH_BUCKETS + MAX_SIZE)   空间复杂度：O(1)
 */
static void hash_index_init(HashIndex *idx) {
    for (int i = 0; i < HASH_BUCKETS; i++) {
        idx->head[i] = -1; /* -1 表示该桶链表为空 */
    }
    for (int i = 0; i < MAX_SIZE; i++) {
        idx->free_stack[i] = MAX_SIZE - 1 - i; /* 栈顶先弹出 0, 1, 2... */
    }
    idx->free_top = MAX_SIZE;
}

/*
 * 功能：向哈希索引中插入一条映射（key -> heap_idx），采用桶头插法
 * 输入：idx - 哈希索引指针；key - 索引关键字（手机号或姓名）；heap_idx - 堆数组下标
 * 输出：分配得到的节点编号（0 ~ MAX_SIZE-1），节点池耗尽返回 -1
 * 前置条件：idx != NULL 且 key != NULL 且 0 <= heap_idx < MAX_SIZE
 * 时间复杂度：O(1)（字符串长度视为常数）   空间复杂度：O(1)
 */
static int hash_index_insert(HashIndex *idx, const char *key, int heap_idx) {
    if (idx->free_top <= 0) {
        return -1;
    }
    int node_id = idx->free_stack[--idx->free_top]; /* O(1) 从空闲栈取出节点 */
    int b = hash_str(key);
    int old_head = idx->head[b];

    /* 写入节点数据并挂载到桶 b 的双向链表头部 */
    idx->nodes[node_id].heap_idx = heap_idx;
    idx->nodes[node_id].bucket = b;
    idx->nodes[node_id].prev = -1;
    idx->nodes[node_id].next = old_head;
    if (old_head != -1) {
        idx->nodes[old_head].prev = node_id;
    }
    idx->head[b] = node_id;
    return node_id;
}

/*
 * 功能：从哈希索引中删除指定节点并回收到空闲栈
 * 说明：因为维护了 prev/next 双向指针与 bucket，无需遍历桶链表即可 O(1) 摘除节点。
 * 输入：idx - 哈希索引指针；node_id - 待删除的节点编号
 * 输出：无
 * 前置条件：idx != NULL 且 node_id 为当前在桶中的合法节点编号
 * 时间复杂度：O(1)   空间复杂度：O(1)
 */
static void hash_index_remove(HashIndex *idx, int node_id) {
    int b = idx->nodes[node_id].bucket;
    int prev = idx->nodes[node_id].prev;
    int next = idx->nodes[node_id].next;

    if (prev != -1) {
        idx->nodes[prev].next = next;
    } else {
        idx->head[b] = next; /* 删除的是桶头节点，更新桶头 */
    }
    if (next != -1) {
        idx->nodes[next].prev = prev;
    }

    idx->free_stack[idx->free_top++] = node_id; /* O(1) 回收节点到空闲栈 */
}

/* ============================================================================
 * [重点算法 5] 堆元素交换与哈希索引 O(1) 联动更新
 * ============================================================================ */

/*
 * 功能：交换堆中下标为 i 和 j 的两件快递，并同步更新它们在两个哈希索引中的 heap_idx
 * 核心要点：二叉堆在 sift_up / sift_down 时会移动数组元素位置；若不同步更新
 *           HashNode.heap_idx，后续通过哈希表查到的下标就会指向错误的包裹。
 * 输入：pq - 优先队列指针；i, j - 待交换的堆数组下标
 * 输出：无
 * 前置条件：pq != NULL 且 0 <= i, j < pq->size
 * 时间复杂度：O(1)   空间复杂度：O(1)
 */
static void swap_heap_items(PriorityQueue *pq, int i, int j) {
    /* 1. 交换堆数组中的快递实体 */
    Package temp = pq->data[i];
    pq->data[i] = pq->data[j];
    pq->data[j] = temp;

    /* 2. 交换手机号索引节点映射，并回写各自的新堆下标 */
    int pn = pq->phone_node[i];
    pq->phone_node[i] = pq->phone_node[j];
    pq->phone_node[j] = pn;
    pq->phone_index.nodes[pq->phone_node[i]].heap_idx = i;
    pq->phone_index.nodes[pq->phone_node[j]].heap_idx = j;

    /* 3. 交换姓名索引节点映射，并回写各自的新堆下标 */
    int nn = pq->name_node[i];
    pq->name_node[i] = pq->name_node[j];
    pq->name_node[j] = nn;
    pq->name_index.nodes[pq->name_node[i]].heap_idx = i;
    pq->name_index.nodes[pq->name_node[j]].heap_idx = j;
}

/* ============================================================================
 * 优先队列初始化与核心堆算法
 * ============================================================================ */

/*
 * 功能：初始化优先队列及手机号/姓名哈希索引
 * 输入：pq - 指向待初始化优先队列的指针
 * 输出：无
 * 前置条件：pq != NULL
 * 时间复杂度：O(HASH_BUCKETS + MAX_SIZE)   空间复杂度：O(1)
 */
void init_queue(PriorityQueue *pq) {
    if (pq == NULL) {
        return;
    }
    pq->size = 0;
    pq->urgent_count = 0;
    pq->large_count = 0;
    pq->small_count = 0;
    hash_index_init(&pq->phone_index);
    hash_index_init(&pq->name_index);
}

/*
 * [重点算法 1] 比较两件快递的优先级（多关键字比较函数）
 * 规则：1. 第一关键字：加急件(1) 优先于 普通件(0)
 *       2. 第二关键字：同优先级时，到件时间(arrival_time)数值越小（越早到）优先级越高
 * 输入：a, b - 指向待比较快递的只读指针
 * 输出：若 a 优先级高于 b 返回 1，否则返回 0
 * 前置条件：a != NULL 且 b != NULL
 * 时间复杂度：O(1)   空间复杂度：O(1)
 */
int is_higher_priority(const Package *a, const Package *b) {
    if (a->is_urgent != b->is_urgent) {
        return a->is_urgent > b->is_urgent;
    }
    return a->arrival_time < b->arrival_time;
}

/*
 * [重点算法 2] 堆的上浮调整（用于新元素插入堆尾后向上恢复堆序）
 * 输入：pq - 优先队列指针；idx - 待上浮元素下标
 * 输出：无
 * 前置条件：pq != NULL 且 0 <= idx < pq->size
 * 时间复杂度：O(log n)   空间复杂度：O(1)
 */
void sift_up(PriorityQueue *pq, int idx) {
    while (idx > 0) {
        int parent = (idx - 1) / 2; /* 下标从 0 开始时的父节点计算公式 */
        /* 若当前节点优先级高于父节点，则交换并继续沿父链上浮 */
        if (is_higher_priority(&pq->data[idx], &pq->data[parent])) {
            swap_heap_items(pq, idx, parent);
            idx = parent;
        } else {
            break; /* 已满足堆序性质，提前结束 */
        }
    }
}

/*
 * [重点算法 3] 堆的下沉调整（用于堆顶出队、堆尾补位后向下恢复堆序）
 * 输入：pq - 优先队列指针；idx - 待下沉元素下标
 * 输出：无
 * 前置条件：pq != NULL 且 0 <= idx < pq->size
 * 时间复杂度：O(log n)   空间复杂度：O(1)
 */
void sift_down(PriorityQueue *pq, int idx) {
    while (1) {
        int left = 2 * idx + 1;  /* 左孩子下标 */
        int right = 2 * idx + 2; /* 右孩子下标 */
        int best = idx;          /* 记录当前节点与左右孩子中优先级最高者 */

        if (left < pq->size && is_higher_priority(&pq->data[left], &pq->data[best])) {
            best = left;
        }
        if (right < pq->size && is_higher_priority(&pq->data[right], &pq->data[best])) {
            best = right;
        }

        if (best != idx) {
            swap_heap_items(pq, idx, best);
            idx = best; /* 继续向子树下沉 */
        } else {
            break; /* 当前节点优先级不低于左右孩子，调整完成 */
        }
    }
}

/*
 * [重点算法 6] 快递入库（插入优先队列，拦截重复取件码与非法坐标，并维护双哈希索引）
 * 输入：pq - 优先队列指针；p - 待入库的快递信息
 * 输出：1-成功，0-队列已满或参数无效，-1-取件码重复，-2-货架坐标/公司/分区越界
 * 前置条件：pq != NULL
 * 时间复杂度：O(n)（含取件码查重）/ 堆插入调整 O(log n) + 哈希插入 O(1)
 * 空间复杂度：O(1)
 */
int push(PriorityQueue *pq, Package p) {
    Package temp;
    if (pq == NULL || pq->size >= MAX_SIZE) {
        return 0; /* 队列已满或指针为空 */
    }
    /* 规范加急件与功能分区的对应关系：加急件固定归入加急专区 */
    if (p.is_urgent == 1) {
        p.zone = ZONE_URGENT;
    } else if (p.zone != ZONE_SMALL && p.zone != ZONE_LARGE) {
        return -2; /* 普通件的功能分区必须为小件区(1)或大件区(2) */
    }

    /* 校验各快递公司独立货架编号范围（顺丰 1~3、京东 1~3、其他 1~16） */
    if ((p.company == COMPANY_SF && (p.area < 1 || p.area > MAX_SF_SHELVES)) ||
        (p.company == COMPANY_JD && (p.area < 1 || p.area > MAX_JD_SHELVES)) ||
        (p.company == COMPANY_OTHER && (p.area < 1 || p.area > MAX_OTHER_SHELVES)) ||
        p.company < COMPANY_SF || p.company > COMPANY_OTHER ||
        p.layer < 1 || p.layer > MAX_LAYER ||
        p.col < 1 || p.col > MAX_COL) {
        return -2; /* 坐标或快递公司越界 */
    }
    /* 校验取件码是否已存在 */
    if (find_by_code(pq, p.pickup_code, &temp)) {
        return -1; /* 取件码重复 */
    }

    /* 先将新元素放入堆尾并建立哈希索引，再更新 size 并执行上浮（严格满足 0 <= pos < size） */
    int pos = pq->size;
    pq->data[pos] = p;
    pq->phone_node[pos] = hash_index_insert(&pq->phone_index, p.phone, pos);
    pq->name_node[pos] = hash_index_insert(&pq->name_index, p.recipient, pos);
    pq->size++;
    sift_up(pq, pos);

    /* O(1) 更新各功能分区实时统计 */
    if (p.zone == ZONE_URGENT) {
        pq->urgent_count++;
    } else if (p.zone == ZONE_LARGE) {
        pq->large_count++;
    } else {
        pq->small_count++;
    }
    return 1;
}

/*
 * [重点算法 6] 取件出库（弹出队首优先级最高的快递，并同步删除/修正哈希索引）
 * 输入：pq - 优先队列指针；out - 用于接收出库快递的结构体指针
 * 输出：成功返回 1，队列为空或参数无效返回 0
 * 前置条件：pq != NULL 且 out != NULL
 * 时间复杂度：O(log n)（哈希删除 O(1) + 堆下沉 O(log n)）   空间复杂度：O(1)
 */
int pop(PriorityQueue *pq, Package *out) {
    if (pq == NULL || out == NULL || pq->size <= 0) {
        return 0; /* 空队列异常处理 */
    }

    *out = pq->data[0]; /* 取出堆顶（优先级最高）快递 */
    if (out->zone == ZONE_URGENT) {
        pq->urgent_count--;
    } else if (out->zone == ZONE_LARGE) {
        pq->large_count--;
    } else {
        pq->small_count--;
    }

    /* 第一步：从手机号和姓名两张哈希索引中 O(1) 摘除原堆顶对应的节点 */
    hash_index_remove(&pq->phone_index, pq->phone_node[0]);
    hash_index_remove(&pq->name_index, pq->name_node[0]);

    pq->size--;
    if (pq->size > 0) {
        /* 第二步：用原堆尾元素填补堆顶，并把堆尾的索引映射同步迁移到下标 0 */
        int last = pq->size;
        pq->data[0] = pq->data[last];
        pq->phone_node[0] = pq->phone_node[last];
        pq->name_node[0] = pq->name_node[last];
        pq->phone_index.nodes[pq->phone_node[0]].heap_idx = 0;
        pq->name_index.nodes[pq->name_node[0]].heap_idx = 0;

        /* 第三步：对新堆顶执行下沉维护堆序（内部交换会自动同步索引） */
        sift_down(pq, 0);
    }
    return 1;
}

/*
 * [重点算法 6] 按指定取件码取件出库（堆内任意位置删除 + 双哈希索引 O(1) 同步维护）
 * 思路：先定位目标下标 idx，摘除其双哈希节点，再用堆尾元素补位到 idx 并回写 heap_idx；
 *       由于补位元素优先级可能高于父节点也可能低于子节点，因此根据父节点比较结果
 *       选择执行 sift_up 或 sift_down 恢复堆序。
 * 输入：pq - 优先队列指针；code - 待出库的取件码；out - 接收出库快递信息的指针（可为 NULL）
 * 输出：成功出库返回 1，未找到或参数无效返回 0
 * 前置条件：pq != NULL 且 code != NULL
 * 时间复杂度：O(n)（定位 O(n) + 哈希删除 O(1) + 堆调整 O(log n)）   空间复杂度：O(1)
 */
int remove_by_code(PriorityQueue *pq, const char *code, Package *out) {
    if (pq == NULL || code == NULL || pq->size <= 0) {
        return 0;
    }

    /* 第一步：顺序定位目标取件码在堆数组中的下标 */
    int idx = -1;
    for (int i = 0; i < pq->size; i++) {
        if (strcmp(pq->data[i].pickup_code, code) == 0) {
            idx = i;
            break;
        }
    }
    if (idx == -1) {
        return 0; /* 未找到该取件码 */
    }

    Package target = pq->data[idx];
    if (out != NULL) {
        *out = target;
    }

    /* 第二步：更新各功能分区实时计数 */
    if (target.zone == ZONE_URGENT) {
        pq->urgent_count--;
    } else if (target.zone == ZONE_LARGE) {
        pq->large_count--;
    } else {
        pq->small_count--;
    }

    /* 第三步：从手机号和姓名两张哈希索引中 O(1) 摘除被删除包裹的节点 */
    hash_index_remove(&pq->phone_index, pq->phone_node[idx]);
    hash_index_remove(&pq->name_index, pq->name_node[idx]);

    pq->size--;
    if (idx < pq->size) {
        /* 第四步：用原堆尾元素填补空缺位置 idx，并同步迁移双哈希映射 */
        int last = pq->size;
        pq->data[idx] = pq->data[last];
        pq->phone_node[idx] = pq->phone_node[last];
        pq->name_node[idx] = pq->name_node[last];
        pq->phone_index.nodes[pq->phone_node[idx]].heap_idx = idx;
        pq->name_index.nodes[pq->name_node[idx]].heap_idx = idx;

        /* 第五步：根据与父节点的优先级关系，决定上浮或下沉恢复堆序 */
        if (idx > 0 && is_higher_priority(&pq->data[idx], &pq->data[(idx - 1) / 2])) {
            sift_up(pq, idx);
        } else {
            sift_down(pq, idx);
        }
    }
    return 1;
}

/* ============================================================================
 * [重点算法 7] 查找算法（取件码顺序查找 + 手机号/姓名哈希索引查找）
 * ============================================================================ */

/*
 * 功能：按取件码顺序查找快递位置
 * 输入：pq - 优先队列指针；code - 待查取件码字符串；out - 输出结果指针（可为 NULL）
 * 输出：找到返回 1，未找到返回 0
 * 前置条件：pq != NULL 且 code != NULL
 * 时间复杂度：O(n)   空间复杂度：O(1)
 */
int find_by_code(const PriorityQueue *pq, const char *code, Package *out) {
    if (pq == NULL || code == NULL) {
        return 0;
    }
    for (int i = 0; i < pq->size; i++) {
        if (strcmp(pq->data[i].pickup_code, code) == 0) {
            if (out != NULL) {
                *out = pq->data[i];
            }
            return 1;
        }
    }
    return 0;
}

/*
 * 功能：按手机号通过哈希索引查找该号码的所有待取快递（支持同手机号多件）
 * 输入：pq - 优先队列指针；phone - 待查手机号；result - 输出数组；capacity - 数组容量
 * 输出：返回写入 result[] 的匹配快递数量
 * 前置条件：pq != NULL 且 phone != NULL 且 result != NULL 且 capacity > 0
 * 时间复杂度：平均 O(1 + r)（r 为匹配记录数），最坏 O(n)
 * 空间复杂度：O(1)
 */
int find_by_phone(const PriorityQueue *pq, const char *phone, Package result[], int capacity) {
    if (pq == NULL || phone == NULL || result == NULL || capacity <= 0) {
        return 0;
    }

    int count = 0;
    int b = hash_str(phone); /* 计算手机号对应哈希桶 */
    /* 遍历该桶链表，用 strcmp 精确过滤哈希冲突的不同手机号 */
    for (int cur = pq->phone_index.head[b]; cur != -1; cur = pq->phone_index.nodes[cur].next) {
        int heap_idx = pq->phone_index.nodes[cur].heap_idx;
        if (strcmp(pq->data[heap_idx].phone, phone) == 0) {
            if (count < capacity) {
                result[count++] = pq->data[heap_idx];
            }
        }
    }
    return count;
}

/*
 * 功能：按收件人姓名通过哈希索引查找所有匹配待取快递（支持重名返回全部匹配项）
 * 输入：pq - 优先队列指针；name - 待查收件人姓名；result - 输出数组；capacity - 数组容量
 * 输出：返回写入 result[] 的匹配快递数量
 * 前置条件：pq != NULL 且 name != NULL 且 result != NULL 且 capacity > 0
 * 时间复杂度：平均 O(1 + r)（r 为匹配记录数），最坏 O(n)
 * 空间复杂度：O(1)
 */
int find_by_name(const PriorityQueue *pq, const char *name, Package result[], int capacity) {
    if (pq == NULL || name == NULL || result == NULL || capacity <= 0) {
        return 0;
    }

    int count = 0;
    int b = hash_str(name); /* 计算姓名对应哈希桶 */
    /* 遍历该桶链表，精确匹配所有同名收件人的待取快递 */
    for (int cur = pq->name_index.head[b]; cur != -1; cur = pq->name_index.nodes[cur].next) {
        int heap_idx = pq->name_index.nodes[cur].heap_idx;
        if (strcmp(pq->data[heap_idx].recipient, name) == 0) {
            if (count < capacity) {
                result[count++] = pq->data[heap_idx];
            }
        }
    }
    return count;
}

/* ============================================================================
 * [重点算法 8] 货架区域 / 功能分区筛选与多关键字插入排序
 * ============================================================================ */

/*
 * 功能：按 (company, area, layer, col) 四关键字比较两件快递的位置先后
 * 输入：a, b - 指向待比较快递的只读指针
 * 输出：若 a 应排在 b 前面返回 1，否则返回 0
 * 前置条件：a != NULL 且 b != NULL
 * 时间复杂度：O(1)   空间复杂度：O(1)
 */
static int is_earlier_pos(const Package *a, const Package *b) {
    if (a->company != b->company) {
        return a->company < b->company;
    }
    if (a->area != b->area) {
        return a->area < b->area;
    }
    if (a->layer != b->layer) {
        return a->layer < b->layer;
    }
    return a->col < b->col;
}

/*
 * 功能：筛选指定快递公司及货架号的所有待取快递，并按层号、列号升序排列
 *       排序算法采用直接插入排序（稳定排序，且单架快递数量较少时常数开销极小）
 * 输入：pq - 优先队列指针；company - 快递公司(1~3)；area - 公司内独立货架号；result - 输出数组
 * 输出：返回该货架找到的快递总数
 * 前置条件：pq != NULL 且 result != NULL（容量 >= MAX_SIZE）
 * 时间复杂度：O(n + k^2)（n 为总件数，k 为该货架件数）
 * 空间复杂度：O(k)
 */
int filter_and_sort_by_area(const PriorityQueue *pq, int company, int area, Package result[]) {
    if (pq == NULL || result == NULL) {
        return 0;
    }

    int count = 0;

    /* 第一步：线性筛选出所有属于目标快递公司与货架号的快递 */
    for (int i = 0; i < pq->size; i++) {
        if (pq->data[i].company == company && pq->data[i].area == area) {
            result[count++] = pq->data[i];
        }
    }

    /* 第二步：直接插入排序，按 (layer 升序, col 升序) 排列 */
    for (int i = 1; i < count; i++) {
        Package key = result[i];
        int j = i - 1;
        while (j >= 0 && is_earlier_pos(&key, &result[j])) {
            result[j + 1] = result[j];
            j--;
        }
        result[j + 1] = key;
    }

    return count;
}

/*
 * 功能：筛选指定功能分区（小件区/大件区/加急专区）的所有待取快递，
 *       并按 (货架号, 层号, 列号) 三关键字升序排列
 * 输入：pq - 优先队列指针；zone - 目标功能分区（1-小件区，2-大件区，3-加急专区）；result - 输出数组
 * 输出：返回该分区找到的快递总数
 * 前置条件：pq != NULL 且 result != NULL（容量 >= MAX_SIZE）
 * 时间复杂度：O(n + k^2)（n 为总件数，k 为该分区件数）
 * 空间复杂度：O(k)
 */
int filter_by_zone(const PriorityQueue *pq, int zone, Package result[]) {
    if (pq == NULL || result == NULL) {
        return 0;
    }

    int count = 0;

    /* 第一步：线性筛选属于目标功能分区的所有快递 */
    for (int i = 0; i < pq->size; i++) {
        if (pq->data[i].zone == zone) {
            result[count++] = pq->data[i];
        }
    }

    /* 第二步：直接插入排序，按 (area, layer, col) 升序排列 */
    for (int i = 1; i < count; i++) {
        Package key = result[i];
        int j = i - 1;
        while (j >= 0 && is_earlier_pos(&key, &result[j])) {
            result[j + 1] = result[j];
            j--;
        }
        result[j + 1] = key;
    }

    return count;
}
