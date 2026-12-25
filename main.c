#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "package.h"

#define DATA_FILE "data.txt"

/* ANSI 终端配色常量（在 Windows 10/11 与 VS Code 内置终端中原生支持） */
#define CLR_RESET  "\x1b[0m"
#define CLR_BOLD   "\x1b[1m"
#define CLR_DIM    "\x1b[2m"
#define CLR_RED    "\x1b[91m"
#define CLR_GREEN  "\x1b[92m"
#define CLR_YELLOW "\x1b[93m"
#define CLR_CYAN   "\x1b[96m"

/* 按终端真实显示宽度打印 UTF-8 字符串（ASCII 计 1 格，中文等宽字符计 2 格），解决中英文混排错位 */
static void print_padded(const char *s, int target_width) {
    int width = 0;
    const unsigned char *p = (const unsigned char *)s;
    fputs(s, stdout);
    while (*p != '\0') {
        if (*p < 0x80) {
            width += 1;
            p += 1;
        } else {
            width += 2;
            p += 1;
            while ((*p & 0xC0) == 0x80) {
                p += 1;
            }
        }
    }
    while (width < target_width) {
        putchar(' ');
        width++;
    }
}

/* 根据功能分区返回对应的 ANSI 颜色前缀 */
static const char *zone_color(int zone) {
    if (zone == ZONE_URGENT) {
        return CLR_RED;
    }
    if (zone == ZONE_LARGE) {
        return CLR_YELLOW;
    }
    return CLR_GREEN;
}

/* ==================== 基础输入与货架/分区转换辅助函数 ==================== */

/* 清空标准输入缓冲区，防止非法输入残留导致菜单死循环 */
static void clear_input_buffer(void) {
    int ch;
    while ((ch = getchar()) != '\n' && ch != EOF) {
    }
}

/* 根据快递公司枚举值返回中文名称 */
static const char *company_name(int company) {
    if (company == COMPANY_SF) {
        return "顺丰";
    }
    if (company == COMPANY_JD) {
        return "京东";
    }
    return "其他";
}

/* 根据货品功能分区枚举值返回中文名称 */
static const char *zone_name(int zone) {
    if (zone == ZONE_URGENT) {
        return "加急专区";
    }
    if (zone == ZONE_LARGE) {
        return "大件区";
    }
    return "小件区";
}

/* 返回指定快递公司的独立货架总数（顺丰 1~3、京东 1~3、其他 1~16） */
static int company_shelf_limit(int company) {
    if (company == COMPANY_SF) {
        return MAX_SF_SHELVES;
    }
    if (company == COMPANY_JD) {
        return MAX_JD_SHELVES;
    }
    return MAX_OTHER_SHELVES;
}

/* 按快递公司生成规范且全局唯一的取件码（顺丰 SF-架-层-号，京东 JD-架-层-号，其他 架-层-号） */
static void format_pickup_code(int company, int shelf, int layer, int seq, char out[16]) {
    if (company == COMPANY_SF) {
        snprintf(out, 16, "SF-%d-%d-%02d", shelf, layer, seq);
    } else if (company == COMPANY_JD) {
        snprintf(out, 16, "JD-%d-%d-%02d", shelf, layer, seq);
    } else {
        snprintf(out, 16, "%d-%d-%02d", shelf, layer, seq);
    }
}

/* 交互式读取快递公司及其独立货架号（全部从 1 开始），成功返回 1，输入无效返回 0 */
static int read_company_and_shelf(int *out_company, int *out_area) {
    int company = 0;
    int shelf = 0;
    for (;;) {
        printf("快递公司 (1-顺丰[1~%d架], 2-京东[1~%d架], 3-其他[1~%d架], 0-返回): ",
               MAX_SF_SHELVES, MAX_JD_SHELVES, MAX_OTHER_SHELVES);
        int ret = scanf("%d", &company);
        if (ret == EOF) {
            return 0;
        }
        if (ret != 1) {
            clear_input_buffer();
            puts("输入格式无效，请输入数字 0~3。");
            continue;
        }
        if (company == 0) {
            return 0;
        }
        if (company >= COMPANY_SF && company <= COMPANY_OTHER) {
            break;
        }
        puts("公司选项无效，请输入 0~3。");
    }

    int limit = company_shelf_limit(company);
    printf("%s货架号 (1~%d，输入 0 返回): ", company_name(company), limit);
    if (scanf("%d", &shelf) != 1 || shelf == 0 || shelf < 1 || shelf > limit) {
        if (shelf != 0) {
            clear_input_buffer();
        }
        return 0;
    }
    *out_company = company;
    *out_area = shelf;
    return 1;
}

/* 格式化打印单个快递的完整详细信息 */
static void print_package(const Package *p) {
    long long t = p->arrival_time;
    long long year = t / 100000000LL;
    long long month = (t / 1000000LL) % 100;
    long long day = (t / 10000LL) % 100;
    long long hour = (t / 100LL) % 100;
    long long minute = t % 100;

    printf("--------------------------------------------\n");
    printf("快递编号: %s   [%s%s]\n",
           p->id, p->is_urgent ? "★ " : "", zone_name(p->zone));
    printf("收 件 人: %s\n", p->recipient);
    printf("手机号码: %s\n", p->phone);
    printf("取 件 码: %s\n", p->pickup_code);
    printf("快递公司: %s（%d号架 第%d层 第%d列）\n",
           company_name(p->company), p->area, p->layer, p->col);
    printf("货品分区: %s\n", zone_name(p->zone));
    printf("到件时间: %04lld-%02lld-%02lld %02lld:%02lld\n", year, month, day, hour, minute);
    printf("--------------------------------------------\n");
}

/* ==================== 数据持久化（文件读写） ==================== */

/* 从数据文件加载历史快递记录到优先队列（同时自动构建双哈希索引） */
static int load_from_file(PriorityQueue *pq, const char *filename) {
    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        return 0; /* 文件不存在时直接返回，由用户后续手动入库 */
    }

    int count = 0;
    Package p;
    /* 每行格式：id name phone code time urgent zone company global_area layer col */
    while (fscanf(fp, "%23s %31s %15s %15s %lld %d %d %d %d %d %d",
                  p.id, p.recipient, p.phone, p.pickup_code,
                  &p.arrival_time, &p.is_urgent, &p.zone, &p.company,
                  &p.area, &p.layer, &p.col) == 11) {
        if (push(pq, p) == 1) {
            count++;
        }
    }

    fclose(fp);
    return count;
}

/* 将当前优先队列中的所有待取快递持久化保存到数据文件 */
static int save_to_file(const PriorityQueue *pq, const char *filename) {
    FILE *fp = fopen(filename, "w");
    if (fp == NULL) {
        return 0;
    }

    for (int i = 0; i < pq->size; i++) {
        const Package *p = &pq->data[i];
        fprintf(fp, "%s %s %s %s %lld %d %d %d %d %d %d\n",
                p->id, p->recipient, p->phone, p->pickup_code,
                p->arrival_time, p->is_urgent, p->zone, p->company,
                p->area, p->layer, p->col);
    }

    fclose(fp);
    return 1;
}

/* ==================== 管理员核心业务交互函数 ==================== */

/*
 * 辅助函数：根据快递公司与包裹类型，自动扫描货架空位并生成唯一取件码
 * 物理容量规则：
 *   - 小件区(1~4层)：每层最多放 MAX_COL(8) 件
 *   - 加急专区：优先黄金高度 2~3 层（满则扩至 1、4 层），每层最多 8 件
 *   - 大件区(底层5~6层)：大件体积大，每层最多放 MAX_LARGE_COL(4) 件
 * 返回：找到空位返回 1，对应区域全部放满返回 0
 */
static int auto_assign_slot(const PriorityQueue *pq, int company, int zone,
                            int *out_area, int *out_layer, int *out_col, char out_code[16]) {
    int occ[MAX_SHELVES + 1][MAX_LAYER + 1][MAX_COL + 1] = {0};
    int layer_cnt[MAX_SHELVES + 1][MAX_LAYER + 1] = {0};
    int limit = company_shelf_limit(company);

    for (int i = 0; i < pq->size; ++i) {
        if (pq->data[i].company != company) {
            continue;
        }
        int a = pq->data[i].area;
        int l = pq->data[i].layer;
        int c = pq->data[i].col;
        if (a >= 1 && a <= limit && l >= 1 && l <= MAX_LAYER && c >= 1 && c <= MAX_COL) {
            occ[a][l][c] = 1;
            layer_cnt[a][l]++;
        }
    }

    int layers[4];
    int layer_num = 0;
    int col_limit = MAX_COL;

    if (zone == ZONE_LARGE) {
        layers[0] = 5;
        layers[1] = 6;
        layer_num = 2;
        col_limit = MAX_LARGE_COL; /* 大件每层最多放 4 件 */
    } else if (zone == ZONE_URGENT) {
        layers[0] = 2;
        layers[1] = 3;
        layers[2] = 1;
        layers[3] = 4;
        layer_num = 4;
        col_limit = MAX_COL;
    } else {
        layers[0] = 1;
        layers[1] = 2;
        layers[2] = 3;
        layers[3] = 4;
        layer_num = 4;
        col_limit = MAX_COL;
    }

    for (int a = 1; a <= limit; ++a) {
        for (int li = 0; li < layer_num; ++li) {
            int l = layers[li];
            if (layer_cnt[a][l] >= col_limit) {
                continue; /* 该层已达物理容量上限 */
            }
            for (int c = 1; c <= col_limit; ++c) {
                if (!occ[a][l][c]) {
                    /* 生成全局唯一的规范取件码（顺丰 SF-1-2-03 / 京东 JD-1-5-01 / 其他 1-2-04） */
                    char cand[16];
                    int seq = c;
                    while (seq <= 99) {
                        format_pickup_code(company, a, l, seq, cand);
                        if (!find_by_code(pq, cand, NULL)) {
                            *out_area = a;
                            *out_layer = l;
                            *out_col = c;
                            strncpy(out_code, cand, 15);
                            out_code[15] = '\0';
                            return 1;
                        }
                        seq++;
                    }
                }
            }
        }
    }
    return 0;
}

/* 功能 1：智能快递入库（先选包裹类型，系统自动查空位并生成取件码；也保留手动模式） */
static void handle_add_package(PriorityQueue *pq) {
    Package p;
    int mode = 1;
    int pkg_type = 0;

    printf("\n>>> 快递入库方式 (1-系统智能分配空位并生成取件码[推荐], 2-手动输入取件码, 0-返回): ");
    if (scanf("%d", &mode) != 1 || (mode != 0 && mode != 1 && mode != 2)) {
        clear_input_buffer();
        puts("[错误] 请输入 0、1 或 2。");
        return;
    }
    if (mode == 0) {
        return;
    }

    printf("快递编号 (如 XY20261224001，输入 0 取消入库): ");
    scanf("%23s", p.id);
    if (strcmp(p.id, "0") == 0) {
        return;
    }

    printf("收件人姓名 (无空格，输入 0 取消): ");
    scanf("%31s", p.recipient);
    if (strcmp(p.recipient, "0") == 0) {
        return;
    }

    printf("收件人手机号 (输入 0 取消): ");
    scanf("%15s", p.phone);
    if (strcmp(p.phone, "0") == 0) {
        return;
    }

    printf("到件时间 (YYYYMMDDHHMM, 如 202612241530): ");
    if (scanf("%lld", &p.arrival_time) != 1) {
        clear_input_buffer();
        puts("[错误] 到件时间格式非法！");
        return;
    }

    printf("包裹类型 (1-普通小件[1~4层/每层8件], 2-大件重物[5~6层/每层限4件], 3-加急件[优先2~3层]): ");
    if (scanf("%d", &pkg_type) != 1 || pkg_type < 1 || pkg_type > 3) {
        clear_input_buffer();
        puts("[错误] 包裹类型只能输入 1、2 或 3！");
        return;
    }

    if (pkg_type == 3) {
        p.is_urgent = 1;
        p.zone = ZONE_URGENT;
    } else if (pkg_type == 2) {
        p.is_urgent = 0;
        p.zone = ZONE_LARGE;
    } else {
        p.is_urgent = 0;
        p.zone = ZONE_SMALL;
    }

    if (mode == 1) {
        printf("快递公司 (1-顺丰, 2-京东, 3-其他): ");
        if (scanf("%d", &p.company) != 1 || p.company < COMPANY_SF || p.company > COMPANY_OTHER) {
            clear_input_buffer();
            puts("[错误] 快递公司只能输入 1、2 或 3！");
            return;
        }
        if (!auto_assign_slot(pq, p.company, p.zone, &p.area, &p.layer, &p.col, p.pickup_code)) {
            printf("\n" CLR_RED "[失败] 【%s】的【%s】货架空位已满，无法自动分配！" CLR_RESET "\n",
                   company_name(p.company), zone_name(p.zone));
            return;
        }
        printf("\n" CLR_CYAN ">>> [智能分配完成]" CLR_RESET "\n");
        printf("    包裹类型：%s%s" CLR_RESET "（%s）\n",
               zone_color(p.zone), zone_name(p.zone),
               p.zone == ZONE_LARGE ? "底层大件格位·每层限4件" : "常规格位·每层8件");
        printf("    分配货架：%s %d架 第%d层 第%d列\n",
               company_name(p.company), p.area, p.layer, p.col);
        printf("    生成取件码：" CLR_BOLD "%s" CLR_RESET "\n", p.pickup_code);
    } else {
        int shelf = 0, layer = 0, num = 0;
        printf("取件码 (顺丰如 SF-1-2-03 / 京东如 JD-1-5-01 / 其他如 12-3-05): ");
        scanf("%15s", p.pickup_code);
        if (strncmp(p.pickup_code, "SF-", 3) == 0 &&
            sscanf(p.pickup_code + 3, "%d-%d-%d", &shelf, &layer, &num) == 3) {
            p.company = COMPANY_SF;
        } else if (strncmp(p.pickup_code, "JD-", 3) == 0 &&
                   sscanf(p.pickup_code + 3, "%d-%d-%d", &shelf, &layer, &num) == 3) {
            p.company = COMPANY_JD;
        } else if (sscanf(p.pickup_code, "%d-%d-%d", &shelf, &layer, &num) == 3) {
            p.company = COMPANY_OTHER;
        } else {
            puts("[错误] 取件码格式无效！顺丰用 SF-架-层-号，京东用 JD-架-层-号，其他用 架-层-号。");
            return;
        }
        int limit = company_shelf_limit(p.company);
        if (shelf < 1 || shelf > limit || layer < 1 || layer > MAX_LAYER || num < 1) {
            printf("[错误] 货架号或层号越界！%s货架范围 1~%d，层号 1~%d。\n",
                   company_name(p.company), limit, MAX_LAYER);
            return;
        }
        p.area = shelf;
        p.layer = layer;
        p.col = ((num - 1) % (p.zone == ZONE_LARGE ? MAX_LARGE_COL : MAX_COL)) + 1;
        if (p.zone == ZONE_LARGE && p.layer < 5) {
            printf(CLR_YELLOW "[温馨提示] 大件快递建议放在底层第 5~6 层以防滑落，本次按第 %d 层入库。" CLR_RESET "\n", p.layer);
        }
    }

    int res = push(pq, p);
    if (res == 1) {
        printf("\n" CLR_GREEN "[成功] 快递 %s（%s | %s | 取件码 %s）已入库！" CLR_RESET
               "当前待取: %d（加急 %d | 大件 %d | 小件 %d）\n",
               p.id, company_name(p.company), zone_name(p.zone), p.pickup_code, pq->size,
               pq->urgent_count, pq->large_count, pq->small_count);
    } else if (res == 0) {
        printf("\n[失败] 驿站已满（上限 %d 件），无法入库！\n", MAX_SIZE);
    } else if (res == -1) {
        printf("\n[失败] 取件码 %s 已存在，请勿重复录入！\n", p.pickup_code);
    } else if (res == -2) {
        printf("\n[失败] 货架坐标或分区无效。\n");
    }
}

/* 功能 2：优先调度出库（优先队列队首出队） */
static void handle_pop_package(PriorityQueue *pq) {
    Package out;
    if (pop(pq, &out) == 1) {
        printf("\n>>> [出库成功] 队首优先级最高的快递信息：\n");
        print_package(&out);
        printf("[提示] 剩余待取: %d 件（加急专区 %d | 大件区 %d | 小件区 %d）\n",
               pq->size, pq->urgent_count, pq->large_count, pq->small_count);
    } else {
        printf("\n[提示] 当前队列为空，没有待取快递！\n");
    }
}

/* 功能 3：管理员按取件码指定出库（人工核销 / 退件处理） */
static void handle_admin_remove_by_code(PriorityQueue *pq) {
    char code[16];
    Package out;
    printf("\n请输入要核销/出库的取件码 (如 SF-1-2-03，输入 0 返回): ");
    if (scanf("%15s", code) != 1 || strcmp(code, "0") == 0) {
        return;
    }
    if (remove_by_code(pq, code, &out) == 1) {
        printf("\n" CLR_GREEN ">>> [指定出库成功] 以下快递已核销出库：" CLR_RESET "\n");
        print_package(&out);
        printf("[提示] 剩余待取: %d 件（加急专区 %d | 大件区 %d | 小件区 %d）\n",
               pq->size, pq->urgent_count, pq->large_count, pq->small_count);
    } else {
        printf("\n" CLR_RED "[提示] 未找到取件码为 %s 的待取快递！" CLR_RESET "\n", code);
    }
}

/* 功能 8：超期滞留件排查（筛选早于截止时间且尚未取走的包裹，按到件时间升序提醒催取） */
static void handle_check_overdue(const PriorityQueue *pq) {
    long long deadline = 0;
    printf("\n请输入滞留判定截止时间 (YYYYMMDDHHMM，如 202612210000；输入 0 返回): ");
    if (scanf("%lld", &deadline) != 1) {
        clear_input_buffer();
        puts("[错误] 时间格式无效！");
        return;
    }
    if (deadline == 0) {
        return;
    }

    Package overdue[MAX_SIZE];
    int count = 0;
    for (int i = 0; i < pq->size; ++i) {
        if (pq->data[i].arrival_time < deadline) {
            overdue[count++] = pq->data[i];
        }
    }

    if (count == 0) {
        printf("\n" CLR_GREEN "[提示] 没有早于 %lld 的滞留快递，货架周转良好！" CLR_RESET "\n", deadline);
        return;
    }

    /* 按到件时间从早到晚插入排序，最久未取的排在最前面优先催取 */
    for (int i = 1; i < count; ++i) {
        Package key = overdue[i];
        int j = i - 1;
        while (j >= 0 && overdue[j].arrival_time > key.arrival_time) {
            overdue[j + 1] = overdue[j];
            j--;
        }
        overdue[j + 1] = key;
    }

    printf("\n" CLR_RED ">>> 共排查出 %d 件超期滞留快递（按到件时间从早到晚排列）：" CLR_RESET "\n\n", count);
    fputs(CLR_CYAN CLR_BOLD, stdout);
    print_padded("到件时间", 18);
    print_padded("取件码", 11);
    print_padded("货架位置", 18);
    print_padded("分区", 11);
    print_padded("收件人", 10);
    print_padded("手机号", 14);
    fputs(CLR_RESET "\n", stdout);
    puts(CLR_DIM "----------------------------------------------------------------------------------" CLR_RESET);
    for (int i = 0; i < count; ++i) {
        long long t = overdue[i].arrival_time;
        char tbuf[24];
        char loc[32];
        snprintf(tbuf, sizeof(tbuf), "%04lld-%02lld-%02lld %02lld:%02lld",
                 t / 100000000LL, (t / 1000000LL) % 100, (t / 10000LL) % 100,
                 (t / 100LL) % 100, t % 100);
        snprintf(loc, sizeof(loc), "%s%d架-%d层-%d列",
                 company_name(overdue[i].company),
                 overdue[i].area,
                 overdue[i].layer, overdue[i].col);

        print_padded(tbuf, 18);
        fputs(CLR_BOLD, stdout);
        print_padded(overdue[i].pickup_code, 11);
        fputs(CLR_RESET, stdout);
        print_padded(loc, 18);
        fputs(zone_color(overdue[i].zone), stdout);
        print_padded(zone_name(overdue[i].zone), 11);
        fputs(CLR_RESET, stdout);
        print_padded(overdue[i].recipient, 10);
        printf("%s\n", overdue[i].phone);
    }
}

/* 功能 4（合并）：管理员综合查询快递（取件码 / 手机号哈希 / 姓名哈希统一入口） */
static void handle_admin_search(const PriorityQueue *pq) {
    int mode = 0;
    printf("\n查询方式 (1-按取件码, 2-按手机号[哈希], 3-按收件人姓名[哈希], 0-返回): ");
    if (scanf("%d", &mode) != 1) {
        clear_input_buffer();
        puts("[错误] 请输入数字 0~3。");
        return;
    }
    if (mode == 0) {
        return;
    }

    if (mode == 1) {
        char code[16];
        Package out;
        printf("请输入要查询的取件码 (如 SF-1-2-03 / JD-1-5-01 / 12-3-05，输入 0 返回): ");
        if (scanf("%15s", code) != 1 || strcmp(code, "0") == 0) {
            return;
        }
        if (find_by_code(pq, code, &out) == 1) {
            printf("\n>>> 查询成功！（%s | %s）\n", company_name(out.company), zone_name(out.zone));
            print_package(&out);
        } else {
            printf("\n[提示] 未找到取件码为 %s 的快递，请核对后重试！\n", code);
        }
        return;
    }

    if (mode == 2 || mode == 3) {
        char key[32];
        Package result[MAX_SIZE];
        printf(mode == 2 ? "请输入手机号 (输入 0 返回): " : "请输入收件人姓名 (输入 0 返回): ");
        if (scanf("%31s", key) != 1 || strcmp(key, "0") == 0) {
            return;
        }

        int count = (mode == 2)
                        ? find_by_phone(pq, key, result, MAX_SIZE)
                        : find_by_name(pq, key, result, MAX_SIZE);
        if (count == 0) {
            printf("\n[提示] 未找到与 \"%s\" 匹配的待取快递。\n", key);
            return;
        }
        printf("\n>>> 哈希索引检索成功！共找到 %d 件匹配快递：\n", count);
        for (int i = 0; i < count; i++) {
            printf("[第 %d/%d 件]\n", i + 1, count);
            print_package(&result[i]);
        }
        return;
    }

    puts("[错误] 无效选项，请输入 0~3。");
}

/* 功能 5：按快递公司及货架号筛选并按 (层号, 列号) 升序展示 */
static void handle_filter_area(const PriorityQueue *pq) {
    int comp = 0;
    int shelf = 0;
    if (!read_company_and_shelf(&comp, &shelf)) {
        puts("货架输入无效。");
        return;
    }

    Package result[MAX_SIZE];
    int count = filter_and_sort_by_area(pq, comp, shelf, result);
    if (count == 0) {
        printf("\n[提示] %s %d号架当前没有任何待取快递。\n", company_name(comp), shelf);
        return;
    }

    printf("\n>>> %s %d号架共有 %d 件待取快递（按层号、列号升序排列）：\n",
           company_name(comp), shelf, count);
    printf("%-6s %-6s %-12s %-10s %-10s %-16s\n",
           "层号", "列号", "取件码", "收件人", "分区", "快递编号");
    printf("------------------------------------------------------------------------\n");
    for (int i = 0; i < count; i++) {
        printf("第%d层  第%d列  %-12s %-10s %-10s %-16s\n",
               result[i].layer,
               result[i].col,
               result[i].pickup_code,
               result[i].recipient,
               zone_name(result[i].zone),
               result[i].id);
    }
}

/* 功能 6（亮点）：货架占用可视化字符画视图（区分小件/大件/加急与分层容量） */
static void handle_visualize_area(const PriorityQueue *pq) {
    int comp = 0;
    int shelf = 0;
    if (!read_company_and_shelf(&comp, &shelf)) {
        puts("货架输入无效。");
        return;
    }

    /* grid[layer][col]: 0-空, 1-小件, 2-大件, 3-加急（同格多件按 3 > 2 > 1 高亮） */
    int grid[MAX_LAYER + 1][MAX_COL + 1] = {0};
    int total = 0;
    int urgent_cnt = 0;
    int large_cnt = 0;
    int small_cnt = 0;

    for (int i = 0; i < pq->size; i++) {
        if (pq->data[i].company == comp && pq->data[i].area == shelf) {
            int l = pq->data[i].layer;
            int c = pq->data[i].col;
            int z = pq->data[i].zone;
            total++;
            if (z == ZONE_URGENT) {
                urgent_cnt++;
            } else if (z == ZONE_LARGE) {
                large_cnt++;
            } else {
                small_cnt++;
            }
            if (z > grid[l][c]) {
                grid[l][c] = z;
            }
        }
    }

    printf("\n======== %s %d号架占用视图 (1~4层小件/加急限8件 | 5~6层大件限4件) ========\n",
           company_name(comp), shelf);
    printf("图例：[ ] 空   [■] 小件   [◆] 大件   [★] 加急\n\n");
    for (int l = 1; l <= MAX_LAYER; l++) {
        printf("第%d层%s: ", l, l == 1 ? "(顶)" : (l == MAX_LAYER ? "(底)" : "    "));
        if (l >= 5) {
            /* 底层大件区：显示 4 个宽格位（若历史数据 5~8 列有件也保留展示） */
            for (int c = 1; c <= MAX_LARGE_COL; c++) {
                if (grid[l][c] == ZONE_URGENT) {
                    printf("[  ★  ] ");
                } else if (grid[l][c] == ZONE_LARGE) {
                    printf("[  ◆  ] ");
                } else if (grid[l][c] == ZONE_SMALL) {
                    printf("[  ■  ] ");
                } else {
                    printf("[     ] ");
                }
            }
            printf(CLR_DIM "(大件层·限%d件)" CLR_RESET "\n", MAX_LARGE_COL);
        } else {
            for (int c = 1; c <= MAX_COL; c++) {
                if (grid[l][c] == ZONE_URGENT) {
                    printf("[★] ");
                } else if (grid[l][c] == ZONE_LARGE) {
                    printf("[◆] ");
                } else if (grid[l][c] == ZONE_SMALL) {
                    printf("[■] ");
                } else {
                    printf("[ ] ");
                }
            }
            printf(CLR_DIM "(常规层·限%d件)" CLR_RESET "\n", MAX_COL);
        }
    }
    printf("            ");
    for (int c = 1; c <= MAX_COL; c++) {
        printf("%d   ", c);
    }
    printf("(常规列号；底层大件对应 1~%d 宽格)\n", MAX_LARGE_COL);
    printf("==================================================================\n");
    printf("该架共 %d 件待取（加急 %d | 大件 %d | 小件 %d）。\n",
           total, urgent_cnt, large_cnt, small_cnt);
}

/* 功能 7：按货品功能分区（小件区/大件区/加急专区）批量筛选并排序展示 */
static void handle_filter_zone(const PriorityQueue *pq) {
    int zone = 0;
    printf("\n请选择功能分区 (1-小件区, 2-大件区, 3-加急专区, 0-返回): ");
    if (scanf("%d", &zone) != 1 || (zone != 0 && (zone < ZONE_SMALL || zone > ZONE_URGENT))) {
        clear_input_buffer();
        puts("[错误] 分区选项无效，请输入 0~3。");
        return;
    }
    if (zone == 0) {
        return;
    }

    Package result[MAX_SIZE];
    int count = filter_by_zone(pq, zone, result);
    if (count == 0) {
        printf("\n[提示] %s当前没有任何待取快递。\n", zone_name(zone));
        return;
    }

    printf("\n>>> %s共有 %d 件待取快递（按公司、货架、层号、列号升序排列）：\n",
           zone_name(zone), count);
    printf("%-10s %-6s %-6s %-12s %-10s %-16s\n",
           "货架", "层号", "列号", "取件码", "收件人", "快递编号");
    printf("------------------------------------------------------------------------\n");
    for (int i = 0; i < count; i++) {
        printf("%s%2d架  第%d层  第%d列  %-12s %-10s %-16s\n",
               company_name(result[i].company),
               result[i].area,
               result[i].layer,
               result[i].col,
               result[i].pickup_code,
               result[i].recipient,
               result[i].id);
    }
}

/* ==================== 身份认证与双角色菜单页面 ==================== */

/* 管理员登录校验（最多允许 3 次尝试） */
static int admin_login(void) {
    char staff_id[24];
    char password[32];

    puts("\n=== 管理人员登录 ===");
    puts("演示账号：M1001 / admin2026（正式部署应改为独立账号文件和安全密码哈希）");
    for (int attempt = 0; attempt < 3; ++attempt) {
        printf("工号（输入 0 返回首页）：");
        if (scanf("%23s", staff_id) != 1 || strcmp(staff_id, "0") == 0) {
            return 0;
        }
        printf("密码：");
        if (scanf("%31s", password) != 1) {
            return 0;
        }
        if (strcmp(staff_id, "M1001") == 0 && strcmp(password, "admin2026") == 0) {
            puts("登录成功。");
            return 1;
        }
        printf("工号或密码错误（剩余尝试 %d 次）。\n", 2 - attempt);
    }
    return 0;
}

/* 辅助函数：按 (快递公司, 货架号, 层号, 列号) 升序整理用户待取清单，方便一趟按货架顺序拿完 */
static void sort_packages_for_pickup(Package list[], int count) {
    for (int i = 1; i < count; ++i) {
        Package key = list[i];
        int j = i - 1;
        while (j >= 0 &&
               (list[j].company > key.company ||
                (list[j].company == key.company && list[j].area > key.area) ||
                (list[j].company == key.company && list[j].area == key.area && list[j].layer > key.layer) ||
                (list[j].company == key.company && list[j].area == key.area && list[j].layer == key.layer && list[j].col > key.col))) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = key;
    }
}

/* 辅助函数：打印用户待取快递清单（含快递公司与货架位置，中英文精确对齐） */
static void print_package_table(const Package list[], int count) {
    printf("\n" CLR_GREEN ">>> 共找到 %d 件待取快递（已按货架顺序排列）：" CLR_RESET "\n\n", count);
    fputs(CLR_CYAN CLR_BOLD, stdout);
    print_padded("取件码", 12);
    print_padded("公司", 8);
    print_padded("货架位置", 18);
    print_padded("分区", 11);
    print_padded("收件人", 10);
    print_padded("快递编号", 16);
    fputs(CLR_RESET "\n", stdout);
    puts(CLR_DIM "---------------------------------------------------------------------------" CLR_RESET);
    for (int i = 0; i < count; ++i) {
        char loc[32];
        snprintf(loc, sizeof(loc), "%d架-%d层-%d列",
                 list[i].area,
                 list[i].layer,
                 list[i].col);

        fputs(CLR_BOLD, stdout);
        print_padded(list[i].pickup_code, 12);
        fputs(CLR_RESET, stdout);

        print_padded(company_name(list[i].company), 8);
        print_padded(loc, 18);

        fputs(zone_color(list[i].zone), stdout);
        print_padded(zone_name(list[i].zone), 11);
        fputs(CLR_RESET, stdout);

        print_padded(list[i].recipient, 10);
        printf("%s\n", list[i].id);
    }
}

/* 辅助函数：提醒收件人名下是否还有未取快递（防止漏拿） */
static void remind_remaining_packages(const PriorityQueue *pq, const char *phone, const char *recipient) {
    Package rest[MAX_SIZE];
    int rem = find_by_phone(pq, phone, rest, MAX_SIZE);
    if (rem <= 0) {
        printf(CLR_GREEN "[提醒] %s 名下已无其他待取快递，全部取齐！" CLR_RESET "\n", recipient);
        return;
    }
    sort_packages_for_pickup(rest, rem);
    printf(CLR_YELLOW "[提醒] %s 名下还有 %d 件待取快递（别漏拿）：" CLR_RESET "\n", recipient, rem);
    for (int i = 0; i < rem; ++i) {
        printf("  - " CLR_BOLD "%s" CLR_RESET "（%s %d架-%d层-%d列 | %s）\n",
               rest[i].pickup_code,
               company_name(rest[i].company),
               rest[i].area,
               rest[i].layer,
               rest[i].col,
               zone_name(rest[i].zone));
    }
}

/* 普通用户查询并支持现场取件出库：跨快递公司一次查全；重名时自动提示输入手机号确认 */
static void handle_user_search_and_pickup(PriorityQueue *pq, int by_name) {
    char key[32];
    Package hits[MAX_SIZE];
    int match_count = 0;
    char target_phone[16] = "";
    char target_name[32] = "";

    printf(by_name ? "请输入收件人姓名（输入 0 返回）：" : "请输入手机号（输入 0 返回）：");
    if (scanf("%31s", key) != 1 || strcmp(key, "0") == 0) {
        return;
    }

    match_count = by_name ? find_by_name(pq, key, hits, MAX_SIZE)
                          : find_by_phone(pq, key, hits, MAX_SIZE);

    if (match_count == 0) {
        printf("\n" CLR_YELLOW "[提示] 没有找到与“%s”匹配的待取快递。" CLR_RESET "\n", key);
        return;
    }

    /* 若按姓名查询，检查是否存在多位不同手机号的重名收件人 */
    if (by_name) {
        int distinct_phones = 1;
        for (int i = 1; i < match_count; ++i) {
            if (strcmp(hits[i].phone, hits[0].phone) != 0) {
                distinct_phones++;
                break;
            }
        }
        if (distinct_phones > 1) {
            char phone[16];
            Package by_phone[MAX_SIZE];
            int final_count = 0;

            printf("\n" CLR_YELLOW "[提示] 发现多位名叫“%s”的收件人，请输入手机号确认身份（输入 0 返回）：" CLR_RESET, key);
            if (scanf("%15s", phone) != 1 || strcmp(phone, "0") == 0) {
                return;
            }
            for (int i = 0; i < match_count; ++i) {
                if (strcmp(hits[i].phone, phone) == 0) {
                    by_phone[final_count++] = hits[i];
                }
            }
            if (final_count == 0) {
                printf("\n" CLR_RED "[提示] 未找到姓名“%s”且手机号为 %s 的待取快递。" CLR_RESET "\n",
                       key, phone);
                return;
            }
            for (int i = 0; i < final_count; ++i) {
                hits[i] = by_phone[i];
            }
            match_count = final_count;
        }
    }

    strncpy(target_phone, hits[0].phone, sizeof(target_phone) - 1);
    strncpy(target_name, hits[0].recipient, sizeof(target_name) - 1);

    /* 查完后进入取件闭环：支持逐件输入取件码出库、输入 all 一键全取，或输入 0 暂不取件 */
    for (;;) {
        match_count = find_by_phone(pq, target_phone, hits, MAX_SIZE);
        if (match_count == 0) {
            printf("\n" CLR_GREEN "[完成] %s 名下全部快递均已取走！" CLR_RESET "\n", target_name);
            return;
        }
        sort_packages_for_pickup(hits, match_count);
        print_package_table(hits, match_count);

        char action[24];
        printf("\n" CLR_CYAN "是否立即取件？" CLR_RESET
               "输入取件码出库 / 输入 " CLR_BOLD "all" CLR_RESET " 一键全取 / 输入 " CLR_BOLD "0" CLR_RESET " 返回：");
        if (scanf("%23s", action) != 1) {
            return;
        }
        if (strcmp(action, "0") == 0) {
            return;
        }

        if (strcmp(action, "all") == 0 || strcmp(action, "ALL") == 0) {
            int picked_cnt = 0;
            for (int i = 0; i < match_count; ++i) {
                Package out;
                if (remove_by_code(pq, hits[i].pickup_code, &out)) {
                    picked_cnt++;
                }
            }
            printf("\n" CLR_GREEN ">>> [一键取件成功] 共取出 %d 件快递（收件人：%s）。" CLR_RESET "\n",
                   picked_cnt, target_name);
            return;
        }

        /* 校验输入的取件码是否属于当前查询到的本人待取清单 */
        int in_list = 0;
        for (int i = 0; i < match_count; ++i) {
            if (strcmp(hits[i].pickup_code, action) == 0) {
                in_list = 1;
                break;
            }
        }
        if (!in_list) {
            printf(CLR_RED "[提示] 取件码 %s 不在当前待取清单中，请核对后重新输入。" CLR_RESET "\n", action);
            continue;
        }

        Package picked;
        if (remove_by_code(pq, action, &picked)) {
            printf("\n" CLR_GREEN ">>> [取件成功] 已出库：%s（%s %d架-%d层-%d列 | %s | %s）" CLR_RESET "\n",
                   picked.pickup_code,
                   company_name(picked.company),
                   picked.area,
                   picked.layer,
                   picked.col,
                   zone_name(picked.zone),
                   picked.id);
        }
    }
}

/* 普通用户直接凭取件码取件（适合短信已有取件码或帮室友代取） */
static void handle_user_pickup_by_code(PriorityQueue *pq) {
    char code[16];
    Package target;

    printf("请输入取件码（如 SF-1-2-03 / JD-1-5-01 / 12-3-05，输入 0 返回）：");
    if (scanf("%15s", code) != 1 || strcmp(code, "0") == 0) {
        return;
    }
    if (!find_by_code(pq, code, &target)) {
        printf("\n" CLR_RED "[提示] 未找到取件码为 %s 的待取快递，请检查是否输错或已取走。" CLR_RESET "\n", code);
        return;
    }

    printf("\n" CLR_CYAN "--- 请核对包裹信息 ---" CLR_RESET "\n");
    printf("取 件 码：" CLR_BOLD "%s" CLR_RESET "\n", target.pickup_code);
    printf("快递公司：%s\n", company_name(target.company));
    printf("货架位置：%s %d架 第%d层 第%d列\n",
           company_name(target.company),
           target.area,
           target.layer,
           target.col);
    printf("货品分区：%s%s" CLR_RESET "\n", zone_color(target.zone), zone_name(target.zone));
    printf("收 件 人：%s\n", target.recipient);
    printf("快递编号：%s\n", target.id);

    char confirm[8];
    printf("\n确认取出该快递吗？(y/n)：");
    if (scanf("%7s", confirm) != 1) {
        return;
    }
    if (confirm[0] != 'y' && confirm[0] != 'Y') {
        puts(CLR_DIM "已取消取件。" CLR_RESET);
        return;
    }

    Package picked;
    if (remove_by_code(pq, code, &picked)) {
        printf("\n" CLR_GREEN ">>> [取件成功] 快递 %s（取件码 %s）已核销出库！" CLR_RESET "\n",
               picked.id, picked.pickup_code);
        remind_remaining_packages(pq, picked.phone, picked.recipient);
    } else {
        puts(CLR_RED "[失败] 出库失败，请重试。" CLR_RESET);
    }
}

/* 普通用户子菜单：贴合真实驿站取件习惯（一次查全 + 扫码/取件码直接出库） */
static void user_page(PriorityQueue *pq) {
    int choice;
    for (;;) {
        puts("\n" CLR_CYAN CLR_BOLD "========== 普通用户取件中心 ==========" CLR_RESET);
        puts(CLR_BOLD "  1." CLR_RESET " 按手机号查询（一次查全）");
        puts(CLR_BOLD "  2." CLR_RESET " 按姓名查询（重名再查手机号）");
        puts(CLR_BOLD "  3." CLR_RESET " 凭取件码直接取件（自取 / 帮室友代取）");
        puts(CLR_DIM  "  0. 返回首页" CLR_RESET);
        printf("请选择操作: ");
        choice = -1;
        int ret = scanf("%d", &choice);
        if (ret == EOF) {
            return;
        }
        if (ret != 1) {
            clear_input_buffer();
            continue;
        }
        if (choice == 0) {
            return;
        } else if (choice == 1) {
            handle_user_search_and_pickup(pq, 0);
        } else if (choice == 2) {
            handle_user_search_and_pickup(pq, 1);
        } else if (choice == 3) {
            handle_user_pickup_by_code(pq);
        } else {
            puts("无效选项，请输入 1、2、3 或 0。");
        }
    }
}

/* 管理人员子菜单 */
static void admin_page(PriorityQueue *pq) {
    int choice;
    do {
        puts("\n" CLR_CYAN CLR_BOLD "========== 管理人员页面 ==========" CLR_RESET);
        printf("待取 " CLR_BOLD "%d" CLR_RESET " 件  |  "
               CLR_RED "加急 %d" CLR_RESET "  |  "
               CLR_YELLOW "大件 %d" CLR_RESET "  |  "
               CLR_GREEN "小件 %d" CLR_RESET "\n",
               pq->size, pq->urgent_count, pq->large_count, pq->small_count);
        printf(CLR_DIM "货架：顺丰(1~%d架) / 京东(1~%d架) / 其他(1~%d架) · 1~4层小件限%d件 / 5~6层大件限%d件" CLR_RESET "\n\n",
               MAX_SF_SHELVES, MAX_JD_SHELVES, MAX_OTHER_SHELVES, MAX_COL, MAX_LARGE_COL);
        puts("  1. 智能快递入库          2. 优先调度出库");
        puts("  3. 按取件码指定出库      4. 综合查询（取件码/手机号/姓名）");
        puts("  5. 按货架筛选排序        6. 货架占用视图");
        puts("  7. 按功能分区查看        8. 超期滞留件排查");
        puts("  9. 保存数据              0. 登出");
        printf("请选择操作: ");
        choice = -1;
        int ret = scanf("%d", &choice);
        if (ret == EOF) {
            return;
        }
        if (ret != 1) {
            clear_input_buffer();
            continue;
        }
        switch (choice) {
            case 1: handle_add_package(pq); break;
            case 2: handle_pop_package(pq); break;
            case 3: handle_admin_remove_by_code(pq); break;
            case 4: handle_admin_search(pq); break;
            case 5: handle_filter_area(pq); break;
            case 6: handle_visualize_area(pq); break;
            case 7: handle_filter_zone(pq); break;
            case 8: handle_check_overdue(pq); break;
            case 9:
                puts(save_to_file(pq, DATA_FILE) ? "数据已保存。" : "保存失败。");
                break;
            case 0: puts("管理员已登出。"); break;
            default: puts("无效选项。");
        }
    } while (choice != 0);
}

/* 程序入口：初始化系统、加载数据并提供角色选择主循环 */
int main(void) {
    static PriorityQueue pq; /* 静态存储区分配，避免占用过多栈空间 */
    int choice;

#ifdef _WIN32
    /* 强制 Windows 控制台使用 UTF-8 编码并开启 ANSI 颜色支持 */
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        if (GetConsoleMode(hOut, &mode)) {
            SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
    }
#endif

    init_queue(&pq);
    int loaded = load_from_file(&pq, DATA_FILE);
    printf(CLR_GREEN "已加载 %d 条记录" CLR_RESET "（"
           CLR_RED "加急 %d" CLR_RESET " | "
           CLR_YELLOW "大件 %d" CLR_RESET " | "
           CLR_GREEN "小件 %d" CLR_RESET "）\n",
           loaded, pq.urgent_count, pq.large_count, pq.small_count);

    for (;;) {
        puts("\n" CLR_CYAN CLR_BOLD "====== 西邮驿站智能调度系统 ======" CLR_RESET);
        printf(CLR_DIM "当前待取：%d 件（加急 %d | 大件 %d | 小件 %d）" CLR_RESET "\n",
               pq.size, pq.urgent_count, pq.large_count, pq.small_count);
        puts(CLR_BOLD "1." CLR_RESET " 管理人员登录   "
             CLR_BOLD "2." CLR_RESET " 普通用户取件/查询   "
             CLR_DIM "0. 退出" CLR_RESET);
        printf("请选择操作: ");
        int ret = scanf("%d", &choice);
        if (ret == EOF) {
            return 0;
        }
        if (ret != 1) {
            clear_input_buffer();
            continue;
        }
        if (choice == 1) {
            if (admin_login()) {
                admin_page(&pq);
            }
        } else if (choice == 2) {
            user_page(&pq);
        } else if (choice == 0) {
            save_to_file(&pq, DATA_FILE);
            puts("系统数据已保存，再见。");
            return 0;
        } else {
            puts("无效选项。");
        }
    }
}
