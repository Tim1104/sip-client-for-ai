# src/contacts — 联系人（PRD 6.7 / 7.3.8）

- `contact_repository.{h,cpp}`：`ContactRepository`
  - CRUD（`save`/`remove`/`get`/`find_by_number`）与校验（同事需分机 3–6 位、客户号码校验、号码去重、客户不可开启 AI 转人工）；
  - 列表筛选 `list(ContactQuery)`：`all | customer(含 vip) | vip | colleague | whitelist` + 搜索（姓名/号码/公司/分机）；
  - `set_ai_handover(id, enabled)`：开启加入候选；关闭若是当前默认转人工目标 → 自动回退 `8005 客服二组` 并给出 Toast 文案；
  - `handover_targets()`：内置队列 8005 排第一 + 开启 `aiHandover` 的同事（按分机升序）；
  - `resolve_ai_transfer_contact(query)`：空 → `Missing required argument: contact`；纯数字 3–6 位 → 分机精确；否则姓名精确 → 唯一前缀/包含；多个命中 → `Ambiguous contact: <q>` + `candidates`；未命中 → `Contact not available for AI transfer: <q>`（不泄露存在性）；
  - `import_csv`（表头 `姓名,号码,类型,公司,分机,技能组,备注,标签`；剥离公式前缀；同号码/同分机更新）与 `export_csv`（UTF-8 BOM、防公式注入）。
- 测试：`tests/test_contacts.cpp`（4 组）。
