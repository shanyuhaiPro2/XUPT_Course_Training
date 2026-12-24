import random
from datetime import datetime, timedelta

# 配置参数（完全满足课程要求并留有余量）
TOTAL_COUNT = 250      # 总记录数 >= 200
URGENT_COUNT = 65      # 加急专区件数 >= 50
LARGE_COUNT = 55       # 大件区件数（默认放置底层 5~6 层，符合西邮驿站 1 最高/6 最低规则）
USER_POOL_SIZE = 160   # 收件人账号池大小（< TOTAL_COUNT，确保产生“同手机号多件”和“重名”测试场景）
MAX_SF_SHELVES = 3     # 顺丰独立货架 1 ~ 3 号
MAX_JD_SHELVES = 3     # 京东独立货架 1 ~ 3 号
MAX_OTHER_SHELVES = 16 # 其他快递独立货架 1 ~ 16 号
MAX_LAYER = 6          # 1（最高层） ~ 6（最底层）
MAX_COL = 8            # 常规层(1~4层) 1 ~ 8 列
MAX_LARGE_COL = 4      # 大件层(5~6层) 1 ~ 4 列（每层限 4 件）
OUTPUT_FILE = "data.txt"

# 功能分区常量（与 package.h 保持一致）
ZONE_SMALL = 1   # 小件区
ZONE_LARGE = 2   # 大件区
ZONE_URGENT = 3  # 加急专区

# 常见姓名库（无空格，方便 C 语言 fscanf 按空格读取）
SURNAMES = ["张", "王", "李", "赵", "刘", "陈", "杨", "黄", "周", "吴", "徐", "孙", "马", "朱", "胡", "林", "郭", "何", "高", "罗"]
GIVEN_NAMES = ["伟", "芳", "娜", "敏", "静", "浩", "宇", "轩", "婷", "杰", "子涵", "欣怡", "雨桐", "梓豪", "思远", "佳琪", "明远", "嘉禾"]


def random_name():
    return random.choice(SURNAMES) + random.choice(GIVEN_NAMES)


def main():
    random.seed(20261221)  # 固定随机种子，保证每次生成可复现（符合答辩复现要求）

    # 预先生成收件人池（每个手机号对应一个固定姓名；不同手机号可能随机到相同姓名，模拟重名）
    users = []
    for u in range(USER_POOL_SIZE):
        name = random_name()
        phone = f"138{(10000000 + u):08d}"
        users.append((name, phone))

    # 划分加急专区（65 件）、大件区（55 件）、小件区（剩余 130 件）
    all_indices = list(range(TOTAL_COUNT))
    urgent_indices = set(random.sample(all_indices, URGENT_COUNT))
    remaining = [idx for idx in all_indices if idx not in urgent_indices]
    large_indices = set(random.sample(remaining, LARGE_COUNT))

    # 基准时间：2026-12-19 08:00，随机分布在 3 天内
    base_time = datetime(2026, 12, 19, 8, 0)

    used_codes = set()
    layer_seq = {}
    records = []

    for i in range(TOTAL_COUNT):
        pkg_id = f"XY20261221{i + 1:03d}"
        # 前 USER_POOL_SIZE 条依次覆盖所有用户，其余随机复用，自然产生“同手机号多件”
        recipient, phone = users[i] if i < USER_POOL_SIZE else random.choice(users)

        if i in urgent_indices:
            is_urgent = 1
            zone = ZONE_URGENT
            layer = random.randint(1, MAX_LAYER)
        elif i in large_indices:
            is_urgent = 0
            zone = ZONE_LARGE
            layer = random.randint(5, MAX_LAYER)  # 大件区默认放置底层 5~6 层
        else:
            is_urgent = 0
            zone = ZONE_SMALL
            layer = random.randint(1, 4)  # 小件区默认放置上中层 1~4 层

        # 顺丰 1~3 架、京东 1~3 架、其他 1~16 架（各公司货架号均独立从 1 开始）
        company = i % 3 + 1
        shelf_limit = MAX_SF_SHELVES if company == 1 else (MAX_JD_SHELVES if company == 2 else MAX_OTHER_SHELVES)
        area = random.randint(1, shelf_limit)
        col = random.randint(1, MAX_LARGE_COL if layer >= 5 else MAX_COL)

        # 生成规范且全局唯一的取件码：顺丰 SF-架-层-号 / 京东 JD-架-层-号 / 其他 架-层-号
        key = (company, area, layer)
        seq = layer_seq.get(key, 0) + 1
        layer_seq[key] = seq
        if company == 1:
            code = f"SF-{area}-{layer}-{seq:02d}"
        elif company == 2:
            code = f"JD-{area}-{layer}-{seq:02d}"
        else:
            code = f"{area}-{layer}-{seq:02d}"
        used_codes.add(code)

        # 生成 YYYYMMDDHHMM 格式的整型时间戳
        offset_minutes = random.randint(0, 3 * 24 * 60)
        arrival_dt = base_time + timedelta(minutes=offset_minutes)
        arrival_time = int(arrival_dt.strftime("%Y%m%d%H%M"))

        records.append(
            f"{pkg_id} {recipient} {phone} {code} {arrival_time} "
            f"{is_urgent} {zone} {company} {area} {layer} {col}"
        )

    # 写入 data.txt（UTF-8 无 BOM 编码）
    with open(OUTPUT_FILE, "w", encoding="utf-8") as f:
        for line in records:
            f.write(line + "\n")

    small_count = TOTAL_COUNT - URGENT_COUNT - LARGE_COUNT
    print(
        f"生成完成！共 {len(records)} 条记录"
        f"（加急专区 {URGENT_COUNT} | 大件区 {LARGE_COUNT} | 小件区 {small_count}，"
        f"覆盖 {USER_POOL_SIZE} 个手机号），已写入 {OUTPUT_FILE}"
    )


if __name__ == "__main__":
    main()
