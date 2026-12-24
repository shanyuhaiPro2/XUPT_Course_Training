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

/* 根据内部全局货架号（1~22）反推所属快递公司 */
static int company_of_area(int area) {
    if (area <= MAX_SF_SHELVES) {
        return COMPANY_SF;
    }
    if (area <= MAX_SF_SHELVES + MAX_JD_SHELVES) {
        return COMPANY_JD;
    }
    return COMPANY_OTHER;
}

/* 将内部全局货架号（1~22）转换为公司内显示货架号（顺丰/京东 1~3，其他 1~16） */
static int local_shelf(int company, int area) {
    if (company == COMPANY_JD) {
        return area - MAX_SF_SHELVES;
    }
    if (company == COMPANY_OTHER) {
        return area - (MAX_SF_SHELVES + MAX_JD_SHELVES);
    }
    return area;
}

/* 将“公司 + 公司内货架号”映射为内部全局货架号（1~22） */
static int global_shelf(int company, int shelf) {
    if (company == COMPANY_JD) {
        return shelf + MAX_SF_SHELVES;
    }
    if (company == COMPANY_OTHER) {
        return shelf + MAX_SF_SHELVES + MAX_JD_SHELVES;
    }
    return shelf;
}

/* 交互式读取快递公司和公司内货架号，返回对应的内部全局货架号（非法输入返回 -1） */
static int read_location_area(void) {
    int company = 0;
    int shelf = 0;
    for (;;) {
        printf("快递公司 (1-顺丰, 2-京东, 3-其他): ");
        if (scanf("%d", &company) != 1) {
            clear_input_buffer();
            puts("输入格式无效，请输入数字 1、2 或 3。");
            continue;
        }
        if (company >= COMPANY_SF && company <= COMPANY_OTHER) {
            break;
        }
        puts("公司选项无效，请输入 1、2 或 3。");
    }

    int limit = (company == COMPANY_OTHER)
                    ? (MAX_AREA - MAX_SF_SHELVES - MAX_JD_SHELVES)
                    : MAX_SF_SHELVES;
    printf("%s货架号 (1~%d): ", company_name(company), limit);
    if (scanf("%d", &shelf) != 1 || shelf < 1 || shelf > limit) {
        clear_input_buffer();
        return -1;
    }
    return global_shelf(company, shelf);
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
    printf("快递公司: %s\n", company_name(p->company));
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

/* 功能 1：快递入库（由取件码 货架-层-号 自动解析公司与货架坐标，无需重复输入货架位置） */
static void handle_add_package(PriorityQueue *pq) {
    Package p;
    int area = 0;
    int layer = 0;
    int num = 0;

    printf("\n>>> 请输入新快递信息：\n");

    printf("快递编号 (如 XY20261221999): ");
    scanf("%23s", p.id);

    printf("收件人姓名 (无空格): ");
    scanf("%31s", p.recipient);

    printf("收件人手机号: ");
    scanf("%15s", p.phone);

    printf("取件码 (格式 货架-层-号，如 12-3-17；顺丰1~3/京东4~6/其他7~22，层1~6): ");
    scanf("%15s", p.pickup_code);
    if (sscanf(p.pickup_code, "%d-%d-%d", &area, &layer, &num) != 3 ||
        area < 1 || area > MAX_AREA ||
        layer < 1 || layer > MAX_LAYER ||
        num < 1) {
        printf("[错误] 取件码格式无效！应为 货架(1~%d)-层(1~%d)-编号(>=1)，如 12-3-17。\n",
               MAX_AREA, MAX_LAYER);
        return;
    }

    printf("到件时间 (YYYYMMDDHHMM, 如 202612210930): ");
    if (scanf("%lld", &p.arrival_time) != 1) {
        clear_input_buffer();
        printf("[错误] 到件时间格式非法！\n");
        return;
    }

    printf("是否加急 (1-加急专区, 0-普通): ");
    if (scanf("%d", &p.is_urgent) != 1 || (p.is_urgent != 0 && p.is_urgent != 1)) {
        clear_input_buffer();
        printf("[错误] 加急标记只能输入 0 或 1！\n");
        return;
    }

    if (p.is_urgent == 1) {
        p.zone = ZONE_URGENT;
    } else {
        printf("货品分区 (1-小件区[推荐1~4层], 2-大件区[推荐底层5~6层]): ");
        if (scanf("%d", &p.zone) != 1 || (p.zone != ZONE_SMALL && p.zone != ZONE_LARGE)) {
            clear_input_buffer();
            printf("[错误] 普通件分区只能输入 1（小件区）或 2（大件区）！\n");
            return;
        }
    }

    /* 由取件码自动推导所属公司与内部货架坐标 */
    p.area = area;
    p.company = company_of_area(area);
    p.layer = layer;
    p.col = ((num - 1) % MAX_COL) + 1;

    if (p.zone == ZONE_LARGE && p.layer < 5) {
        printf("[温馨提示] 大件快递建议放置在底层第 5~6 层以防滑落，本次仍按第 %d 层入库。\n", p.layer);
    }

    int res = push(pq, p);
    if (res == 1) {
        printf("\n[成功] 快递 %s（%s | %s | 取件码 %s）已入库！当前待取: %d（加急 %d | 大件 %d | 小件 %d）\n",
               p.id, company_name(p.company), zone_name(p.zone), p.pickup_code, pq->size,
               pq->urgent_count, pq->large_count, pq->small_count);
    } else if (res == 0) {
        printf("\n[失败] 驿站已满（上限 %d 件），无法入库！\n", MAX_SIZE);
    } else if (res == -1) {
        printf("\n[失败] 取件码 %s 已存在，请勿重复录入！\n", p.pickup_code);
    } else if (res == -2) {
        printf("\n[失败] 取件码对应的货架或分区无效。\n");
    }
}

/* 功能 2：取件出库（优先队列队首出队） */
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

/* 功能 3：按取件码查询快递信息（取件码本身即包含货架-层-编号位置） */
static void handle_find_package(const PriorityQueue *pq) {
    char code[16];
    Package out;
    printf("\n请输入要查询的取件码 (如 12-3-17): ");
    scanf("%15s", code);

    if (find_by_code(pq, code, &out) == 1) {
        printf("\n>>> 查询成功！（%s | %s）\n", company_name(out.company), zone_name(out.zone));
        print_package(&out);
    } else {
        printf("\n[提示] 未找到取件码为 %s 的快递，请核对后重试！\n", code);
    }
}

/* 功能 4：按货架区域筛选并按 (层号, 列号) 升序展示 */
static void handle_filter_area(const PriorityQueue *pq) {
    int area = read_location_area();
    if (area < 0) {
        puts("货架输入无效。");
        return;
    }

    int comp = company_of_area(area);
    int shelf = local_shelf(comp, area);
    Package result[MAX_SIZE];
    int count = filter_and_sort_by_area(pq, area, result);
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

/* 功能 5（亮点）：货架占用可视化字符画视图（区分小件/大件/加急） */
static void handle_visualize_area(const PriorityQueue *pq) {
    int area = read_location_area();
    if (area < 0) {
        puts("货架输入无效。");
        return;
    }

    int comp = company_of_area(area);
    int shelf = local_shelf(comp, area);

    /* grid[layer][col]: 0-空, 1-小件, 2-大件, 3-加急（同格多件按 3 > 2 > 1 高亮） */
    int grid[MAX_LAYER + 1][MAX_COL + 1] = {0};
    int total = 0;
    int urgent_cnt = 0;
    int large_cnt = 0;
    int small_cnt = 0;

    for (int i = 0; i < pq->size; i++) {
        if (pq->data[i].area == area) {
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

    printf("\n======== %s %d号架占用视图 (%d层×%d列，1层最高/6层最低) ========\n",
           company_name(comp), shelf, MAX_LAYER, MAX_COL);
    printf("图例：[ ] 空   [■] 小件   [◆] 大件   [★] 加急\n\n");
    for (int l = 1; l <= MAX_LAYER; l++) {
        printf("第%d层%s: ", l, l == 1 ? "(顶)" : (l == MAX_LAYER ? "(底)" : "    "));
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
        printf("\n");
    }
    printf("            ");
    for (int c = 1; c <= MAX_COL; c++) {
        printf("%d   ", c);
    }
    printf("(列号)\n");
    printf("==================================================\n");
    printf("该架共 %d 件待取（加急 %d | 大件 %d | 小件 %d）。\n",
           total, urgent_cnt, large_cnt, small_cnt);
}

/* 功能 6（拓展）：管理员按手机号或姓名使用哈希索引查询全部匹配快递 */
static void handle_admin_index_search(const PriorityQueue *pq) {
    int mode = 0;
    char key[32];
    Package result[MAX_SIZE];

    printf("\n查询方式 (1-按手机号, 2-按姓名): ");
    if (scanf("%d", &mode) != 1 || (mode != 1 && mode != 2)) {
        clear_input_buffer();
        puts("[错误] 请输入 1 或 2。");
        return;
    }

    printf(mode == 1 ? "请输入手机号: " : "请输入收件人姓名: ");
    scanf("%31s", key);

    int count = (mode == 1)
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
}

/* 功能 7（拓展）：按货品功能分区（小件区/大件区/加急专区）批量筛选并排序展示 */
static void handle_filter_zone(const PriorityQueue *pq) {
    int zone = 0;
    printf("\n请选择功能分区 (1-小件区, 2-大件区, 3-加急专区): ");
    if (scanf("%d", &zone) != 1 || zone < ZONE_SMALL || zone > ZONE_URGENT) {
        clear_input_buffer();
        puts("[错误] 分区选项无效，请输入 1、2 或 3。");
        return;
    }

    Package result[MAX_SIZE];
    int count = filter_by_zone(pq, zone, result);
    if (count == 0) {
        printf("\n[提示] %s当前没有任何待取快递。\n", zone_name(zone));
        return;
    }

    printf("\n>>> %s共有 %d 件待取快递（按货架、层号、列号升序排列）：\n",
           zone_name(zone), count);
    printf("%-10s %-6s %-6s %-12s %-10s %-16s\n",
           "货架", "层号", "列号", "取件码", "收件人", "快递编号");
    printf("------------------------------------------------------------------------\n");
    for (int i = 0; i < count; i++) {
        printf("%s%2d架  第%d层  第%d列  %-12s %-10s %-16s\n",
               company_name(result[i].company),
               local_shelf(result[i].company, result[i].area),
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
        printf("工号：");
        scanf("%23s", staff_id);
        printf("密码：");
        scanf("%31s", password);
        if (strcmp(staff_id, "M1001") == 0 && strcmp(password, "admin2026") == 0) {
            puts("登录成功。");
            return 1;
        }
        printf("工号或密码错误（剩余尝试 %d 次）。\n", 2 - attempt);
    }
    return 0;
}

/* 辅助函数：简洁打印一批快递的取件码、分区、收件人与快递编号（无货架位置列，中英文精确对齐） */
static void print_package_table(const Package list[], int count) {
    printf("\n" CLR_GREEN ">>> 共找到 %d 件待取快递：" CLR_RESET "\n\n", count);
    fputs(CLR_CYAN CLR_BOLD, stdout);
    print_padded("取件码", 12);
    print_padded("分区", 12);
    print_padded("收件人", 10);
    print_padded("快递编号", 16);
    fputs(CLR_RESET "\n", stdout);
    puts(CLR_DIM "--------------------------------------------------" CLR_RESET);
    for (int i = 0; i < count; ++i) {
        fputs(CLR_BOLD, stdout);
        print_padded(list[i].pickup_code, 12);
        fputs(CLR_RESET, stdout);

        fputs(zone_color(list[i].zone), stdout);
        print_padded(zone_name(list[i].zone), 12);
        fputs(CLR_RESET, stdout);

        print_padded(list[i].recipient, 10);
        printf("%s\n", list[i].id);
    }
}

/* 普通用户查询：先选定快递公司，再按手机号或姓名查询；若姓名存在重名则提示输入手机号区分 */
static void handle_user_search(const PriorityQueue *pq, int company, int by_name) {
    char key[32];
    Package all_hits[MAX_SIZE];
    Package filtered[MAX_SIZE];
    int match_count = 0;

    printf(by_name ? "请输入收件人姓名：" : "请输入手机号：");
    scanf("%31s", key);

    int raw_count = by_name ? find_by_name(pq, key, all_hits, MAX_SIZE)
                            : find_by_phone(pq, key, all_hits, MAX_SIZE);

    /* 仅保留用户所选快递公司的包裹 */
    for (int i = 0; i < raw_count; ++i) {
        if (all_hits[i].company == company) {
            filtered[match_count++] = all_hits[i];
        }
    }

    if (match_count == 0) {
        printf("\n" CLR_YELLOW "[提示] 在【%s】名下没有找到匹配的待取快递。" CLR_RESET "\n",
               company_name(company));
        return;
    }

    /* 若按姓名查询，检查是否存在多个不同手机号（重名） */
    if (by_name) {
        int distinct_phones = 1;
        for (int i = 1; i < match_count; ++i) {
            if (strcmp(filtered[i].phone, filtered[0].phone) != 0) {
                distinct_phones++;
                break;
            }
        }
        if (distinct_phones > 1) {
            char phone[16];
            Package by_phone[MAX_SIZE];
            int final_count = 0;

            printf("\n" CLR_YELLOW "[提示] 在【%s】发现多位名叫“%s”的收件人，请输入手机号确认：" CLR_RESET,
                   company_name(company), key);
            scanf("%15s", phone);

            for (int i = 0; i < match_count; ++i) {
                if (strcmp(filtered[i].phone, phone) == 0) {
                    by_phone[final_count++] = filtered[i];
                }
            }
            if (final_count == 0) {
                printf("\n" CLR_RED "[提示] 在【%s】未找到姓名“%s”且手机号为 %s 的待取快递。" CLR_RESET "\n",
                       company_name(company), key, phone);
                return;
            }
            print_package_table(by_phone, final_count);
            return;
        }
    }

    print_package_table(filtered, match_count);
}

/* 普通用户子菜单：第一步选择快递公司，第二步选择按手机号或姓名查询 */
static void user_page(const PriorityQueue *pq) {
    int company;
    for (;;) {
        puts("\n" CLR_CYAN CLR_BOLD "========== 普通用户页面 ==========" CLR_RESET);
        puts("第一步：请选择快递公司");
        puts(CLR_BOLD "1." CLR_RESET " 顺丰   "
             CLR_BOLD "2." CLR_RESET " 京东   "
             CLR_BOLD "3." CLR_RESET " 其他   "
             CLR_DIM "0. 返回首页" CLR_RESET);
        printf("请选择: ");
        company = -1;
        if (scanf("%d", &company) != 1) {
            clear_input_buffer();
            continue;
        }
        if (company == 0) {
            return;
        }
        if (company < COMPANY_SF || company > COMPANY_OTHER) {
            puts("无效选项，请输入 1、2、3 或 0。");
            continue;
        }

        int mode;
        do {
            printf("\n" CLR_CYAN "--- 当前查询：%s ---" CLR_RESET "\n", company_name(company));
            puts(CLR_BOLD "1." CLR_RESET " 按手机号查询   "
                 CLR_BOLD "2." CLR_RESET " 按姓名查询   "
                 CLR_DIM "0. 重选快递公司" CLR_RESET);
            printf("请选择操作: ");
            mode = -1;
            if (scanf("%d", &mode) != 1) {
                clear_input_buffer();
                continue;
            }
            if (mode == 1) {
                handle_user_search(pq, company, 0);
            } else if (mode == 2) {
                handle_user_search(pq, company, 1);
            }
        } while (mode != 0);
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
        printf(CLR_DIM "货架：顺丰 3 架 / 京东 3 架 / 其他 16 架（%d 层 × %d 列）" CLR_RESET "\n\n",
               MAX_LAYER, MAX_COL);
        puts("  1. 快递入库              2. 优先出库");
        puts("  3. 按取件码查询          4. 按货架筛选排序");
        puts("  5. 货架占用视图          6. 手机号/姓名哈希查询");
        puts("  7. 按功能分区查看        8. 保存数据");
        puts(CLR_DIM "  0. 登出" CLR_RESET);
        printf("请选择操作: ");
        choice = -1;
        if (scanf("%d", &choice) != 1) {
            clear_input_buffer();
            continue;
        }
        switch (choice) {
            case 1: handle_add_package(pq); break;
            case 2: handle_pop_package(pq); break;
            case 3: handle_find_package(pq); break;
            case 4: handle_filter_area(pq); break;
            case 5: handle_visualize_area(pq); break;
            case 6: handle_admin_index_search(pq); break;
            case 7: handle_filter_zone(pq); break;
            case 8:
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
             CLR_BOLD "2." CLR_RESET " 普通用户查询   "
             CLR_DIM "0. 退出" CLR_RESET);
        printf("请选择操作: ");
        if (scanf("%d", &choice) != 1) {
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
