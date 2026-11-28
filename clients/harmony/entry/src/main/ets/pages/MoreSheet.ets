/**
 * 鸿蒙端「更多功能」层：分数 / 金币 / 抽奖 / 日志 / 初始化 / 学生历程
 * 覆盖网页端对应页面，数据流与网页一致（GET 整包 → 本地改 → POST 覆盖）。
 */
import { ClassApi, ScoreRow } from '../model/Api';

@Component
export struct MoreSheet {
  onClose: () => void = () => {};
  @State tab: number = 0;
  @State busy: boolean = false;
  @State msg: string = '';
  @State rows: ScoreRow[] = [];
  @State logs: string[] = [];
  @State journalText: string = '';
  @State metaTypes: string[] = [];
  @State metaNames: string[] = [];
  @State extra: string[] = [];
  @State eventLines: string[] = [];
  @State sid: string = '';
  @State delta: string = '+2';
  @State reason: string = '';
  @State initCount: string = '51';
  @State initSubjects: string = '语文,数学';
  @State journalInput: string = '';
  @State groupName: string = '';
  @State groupSid: string = '';
  @State groupLines: string[] = [];
  @State reportLines: string[] = [];
  @State batchDelta: string = '2';
  @State batchReason: string = '';
  @State uidSid: string = '';
  @State uidHex: string = '';
  @State uidLines: string[] = [];
  @State logFilter: string = '';
  @State raw: string = '';
  @State goldLines: string[] = [];
  @State rankLines: string[] = [];
  @State poolLines: string[] = [];
  @State exAmount: string = '10';
  @State punId: string = '';
  @State witnessSid: string = '';
  @State punSuccess: boolean = true;
  @State typesText: string = '';
  @State importText: string = '';
  @State username: string = '';
  @State newName: string = '';
  @State oldPass: string = '';
  @State newPass: string = '';
  @State confirmPass: string = '';

  aboutToAppear(): void {
    this.reload();
  }

  async reload(): Promise<void> {
    this.busy = true;
    try {
      const json = await ClassApi.load();
      this.raw = json;
      this.rows = ClassApi.rowsOf(json);
      this.logs = ClassApi.logsText(json, 40);
      this.goldLines = ClassApi.goldLines(json);
      this.rankLines = ClassApi.rankLines(json);
      this.poolLines = ClassApi.punishmentPoolLines(json);
      const meta = await ClassApi.meta();
      const o = JSON.parse(meta) as Record<string, Object>;
      const types = o['types'] as Record<string, Object>;
      const names = o['subjectNames'] as Record<string, Object>;
      const t: string[] = [];
      const n: string[] = [];
      if (types !== undefined) {
        Object.keys(types).forEach((k) => {
          t.push(`科目${k}：${(types[k] as Object[]).length} 种`);
        });
      }
      if (names !== undefined) {
        Object.keys(names).forEach((k) => { n.push(`${k}=${names[k] as string}`); });
      }
      this.metaTypes = t;
      this.metaNames = n;
      this.extra = ClassApi.extraLines(json);
      this.eventLines = ClassApi.eventLines(json);
      this.groupLines = ClassApi.groupLines(json);
      this.reportLines = ClassApi.reportText(json);
      this.uidLines = await ClassApi.uuidsText();
    } catch (e) {
      this.msg = '读取失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doAdjust(useGold: boolean): Promise<void> {
    const v = parseFloat(this.delta);
    if (isNaN(v)) { this.msg = '变化要填数字'; return; }
    this.busy = true;
    try {
      this.msg = await ClassApi.adjust(this.sid, useGold ? 0 : v, useGold ? v : 0, this.reason);
      await this.reload();
    } catch (e) {
      this.msg = '失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doGacha(times: number): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.gacha(this.sid, times);
      await this.reload();
    } catch (e) {
      this.msg = '失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doBindUid(): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.bindUid(this.uidHex.trim(), Number(this.uidSid));
      this.uidLines = await ClassApi.uuidsText();
    } catch (e) {
      this.msg = '绑定失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doGroup(op: string): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.groupEdit(this.groupName.trim(), this.groupSid.trim(), op);
      await this.reload();
    } catch (e) {
      this.msg = '操作失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doReportWrite(op: string): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.reportWrite(op);
      await this.reload();
    } catch (e) {
      this.msg = '操作失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doReportBatch(): Promise<void> {
    const v = Number(this.batchDelta);
    if (isNaN(v) || v === 0) { this.msg = '加减值要填非 0 数字'; return; }
    this.busy = true;
    try {
      this.msg = await ClassApi.reportBatch(v, this.batchReason);
      await this.reload();
    } catch (e) {
      this.msg = '操作失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doRunEvents(): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.runAutoEvents();
      await this.reload();
    } catch (e) {
      this.msg = '执行失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doInit(): Promise<void> {
    const n = parseInt(this.initCount);
    const subs = this.initSubjects.split(',').map((s) => s.trim()).filter((s) => s.length > 0);
    if (isNaN(n) || n <= 0 || subs.length === 0) { this.msg = '学生数/科目不对'; return; }
    const types: Record<string, Object> = {};
    this.typesText.split('\n').forEach((line: string) => {
      const t = line.trim();
      if (t.length === 0) return;
      const eq = t.indexOf('=');
      if (eq < 0) return;
      const key = t.substring(0, eq).trim();
      const vals = t.substring(eq + 1).split('，').join(',').split('、').join(',')
        .split(',').map((s: string) => s.trim()).filter((s: string) => s.length > 0);
      const idx = subs.indexOf(key);
      if (idx >= 0 && vals.length > 0) types[idx.toString()] = vals;
    });
    this.busy = true;
    try {
      this.msg = await ClassApi.initHomework(n, subs, types);
      await this.reload();
    } catch (e) {
      this.msg = '失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doDrawPun(): Promise<void> {
    if (this.sid.length === 0) { this.msg = '先填学号'; return; }
    this.busy = true;
    try {
      this.msg = await ClassApi.drawPunishment(this.sid);
      await this.reload();
    } catch (e) {
      this.msg = '抽取失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doCompletePun(): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.completePunishment(this.sid, this.punId.trim(), this.witnessSid.trim(), this.punSuccess);
      await this.reload();
    } catch (e) {
      this.msg = '完成失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doExchange(toGold: boolean): Promise<void> {
    const v = parseFloat(this.exAmount);
    if (isNaN(v) || v <= 0) { this.msg = '数量要填正数'; return; }
    this.busy = true;
    try {
      this.msg = await ClassApi.exchange(this.sid, v, toGold);
      await this.reload();
    } catch (e) {
      this.msg = '兑换失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doImport(): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.importBackup(this.importText);
      this.importText = '';
      await this.reload();
    } catch (e) {
      this.msg = '导入失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doChangeName(): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.changeDisplayName(this.username.trim(), this.newName);
      await this.reload();
    } catch (e) {
      this.msg = '修改失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async doChangePass(): Promise<void> {
    this.busy = true;
    try {
      this.msg = await ClassApi.changePassword(this.username.trim(), this.oldPass, this.newPass, this.confirmPass);
      this.oldPass = ''; this.newPass = ''; this.confirmPass = '';
    } catch (e) {
      this.msg = '修改失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async loadJournal(): Promise<void> {
    const id = parseInt(this.sid);
    if (isNaN(id)) { this.msg = '学号要填数字'; return; }
    this.busy = true;
    try {
      this.journalText = await ClassApi.journal(id);
    } catch (e) {
      this.msg = '读取失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  async addJournal(): Promise<void> {
    const id = parseInt(this.sid);
    if (isNaN(id) || this.journalInput.length === 0) { return; }
    this.busy = true;
    try {
      await ClassApi.journalAdd(id, this.journalInput);
      this.journalInput = '';
      this.journalText = await ClassApi.journal(id);
      this.msg = '已追加';
    } catch (e) {
      this.msg = '失败：' + (e as Error).message;
    }
    this.busy = false;
  }

  @Builder
  tabBar() {
    Row({ space: 6 }) {
      ForEach(['分数', '金币', '日志', '初始化', '历程', '分组', '汇报', '硬件', '其它', '自动', '惩罚', '排名'], (label: string, i: number) => {
        Button(label)
          .fontSize(12)
          .backgroundColor(this.tab === i ? '#3478f6' : '#f2f2f2')
          .fontColor(this.tab === i ? Color.White : '#333333')
          .onClick(() => { this.tab = i; })
      })
    }
    .width('100%')
  }

  build() {
    Column({ space: 10 }) {
      Row({ space: 8 }) {
        Text('更多功能').fontSize(17).fontWeight(FontWeight.Bold).layoutWeight(1)
        Text(this.busy ? '处理中…' : '关闭').fontSize(13).fontColor('#3478f6')
          .onClick(() => { if (!this.busy) { this.onClose(); } })
      }
      this.tabBar()
      if (this.msg.length > 0) {
        Text(this.msg).fontSize(12).fontColor('#3478f6').width('100%')
      }
      Scroll() {
        Column({ space: 8 }) {
          if (this.tab === 0 || this.tab === 1) {
            ForEach(this.rows, (r: ScoreRow) => {
              Row({ space: 6 }) {
                Text(`${r.name}`).fontSize(14).layoutWeight(1)
                Text(`学号 ${r.sid}`).fontSize(11).fontColor('#999999')
                Text(r.score.toFixed(1)).fontSize(14).fontWeight(FontWeight.Bold)
                  .fontColor('#e04a3a')
                Text(`💰${Math.round(r.gold)}`).fontSize(12).fontColor('#c49b2a')
              }
              .width('100%')
              .padding(8)
              .backgroundColor(Color.White)
              .borderRadius(8)
              .onClick(() => { this.sid = r.sid; })
            }, (r: ScoreRow) => r.sid)

            TextInput({ placeholder: '学号', text: this.sid })
              .onChange((v: string) => { this.sid = v; })
            TextInput({ placeholder: '变化，例如 +2', text: this.delta })
              .onChange((v: string) => { this.delta = v; })
            TextInput({ placeholder: '原因（写入操作日志）', text: this.reason })
              .onChange((v: string) => { this.reason = v; })
            Row({ space: 8 }) {
              Button('提交分数调整').fontSize(13).layoutWeight(1).onClick(() => { this.doAdjust(false); })
              Button('金币调整').fontSize(13).layoutWeight(1).backgroundColor('#c49b2a')
                .onClick(() => { this.doAdjust(true); })
            }
            Text('抽奖：周五 12:00 后 · 单抽 160 / 十连 1600 · 奖励按 rewards 权重抽')
              .fontSize(11).fontColor('#888888').width('100%')
            Row({ space: 8 }) {
              Button('单抽').fontSize(13).layoutWeight(1).onClick(() => { this.doGacha(1); })
              Button('十连').fontSize(13).layoutWeight(1).onClick(() => { this.doGacha(10); })
            }
            if (this.tab === 1) {
              Text('金币兑换（汇率每次兑换后刷新）').fontSize(12).fontWeight(FontWeight.Bold)
              TextInput({ placeholder: '兑换数量，如 10', text: this.exAmount })
                .onChange((v: string) => { this.exAmount = v; })
              Row({ space: 8 }) {
                Button('学分 → 金币').fontSize(12).layoutWeight(1).onClick(() => { this.doExchange(true); })
                Button('金币 → 学分').fontSize(12).layoutWeight(1).onClick(() => { this.doExchange(false); })
              }
              ForEach(this.goldLines, (l: string) => {
                Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                  .backgroundColor(Color.White).borderRadius(6)
              }, (l: string, i: number) => `${i}-${l}`)
            }
          }

          if (this.tab === 2) {
            TextInput({ placeholder: '筛选：学生 / 操作 / 原因', text: this.logFilter })
              .onChange((v: string) => { this.logFilter = v; })
            if (this.logs.length === 0) {
              Text('（暂无日志）').fontSize(12).fontColor('#888888')
            }
            ForEach(this.logFilter.length > 0 ? this.logs.filter((x: string) => x.indexOf(this.logFilter) >= 0) : this.logs, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%')
                .padding(6).backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
          }

          if (this.tab === 3) {
            Text('⚠ 初始化会重建作业数据，已有记录清空').fontSize(11).fontColor('#e04a3a')
            TextInput({ placeholder: '学生数', text: this.initCount })
              .onChange((v: string) => { this.initCount = v; })
            TextInput({ placeholder: '科目，逗号分隔', text: this.initSubjects })
              .onChange((v: string) => { this.initSubjects = v; })
            Text('作业种类（可选，每行 科目=种类1,种类2；留空=整科已交）').fontSize(11).fontColor('#888888').width('100%')
            TextArea({ placeholder: '语文=单元卷,练习册\n数学=口算', text: this.typesText })
              .onChange((v: string) => { this.typesText = v; })
              .height(80)
            Button('执行初始化').fontSize(13).onClick(() => { this.doInit(); })
            Text('已配置的作业种类').fontSize(13).fontWeight(FontWeight.Bold).width('100%')
            if (this.metaTypes.length === 0) {
              Text('（没配种类：按整科已交计）').fontSize(11).fontColor('#888888')
            }
            ForEach(this.metaTypes, (t: string) => {
              Text(t).fontSize(11).fontColor('#555555')
            }, (t: string, i: number) => `${i}-${t}`)
          }

          if (this.tab === 9) {
            Text('自动事件（规则同网页：daily / weekly / monthly，同一天只跑一次）')
              .fontSize(11).fontColor('#888888').width('100%')
            ForEach(this.eventLines, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
            Button('▶ 立即执行到期事件').fontSize(13).onClick(() => { this.doRunEvents(); })
          }

          if (this.tab === 5) {
            Text('分组管理（建组 / 删组 / 加人 / 移人，数据与网页同一份）')
              .fontSize(11).fontColor('#888888').width('100%')
            TextInput({ placeholder: '分组名，如 第一组', text: this.groupName })
              .onChange((v: string) => { this.groupName = v; })
            TextInput({ placeholder: '学号', text: this.groupSid })
              .onChange((v: string) => { this.groupSid = v; })
            Row({ space: 6 }) {
              Button('创建').fontSize(12).onClick(() => { this.doGroup('create'); })
              Button('删除').fontSize(12).onClick(() => { this.doGroup('delete'); })
              Button('加人').fontSize(12).onClick(() => { this.doGroup('add'); })
              Button('移人').fontSize(12).onClick(() => { this.doGroup('remove'); })
            }.width('100%')
            ForEach(this.groupLines, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
            Text(this.msg).fontSize(11).fontColor('#3478f6')
          }

          if (this.tab === 6) {
            Text('每日汇报（写操作与网页一致：全部已汇报 / 批量加减 / 重置）')
              .fontSize(11).fontColor('#888888').width('100%')
            ForEach(this.reportLines, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
            Row({ space: 6 }) {
              TextInput({ placeholder: '加减值，如 2', text: this.batchDelta })
                .width(110).onChange((v: string) => { this.batchDelta = v; })
              TextInput({ placeholder: '原因', text: this.batchReason })
                .layoutWeight(1).onChange((v: string) => { this.batchReason = v; })
            }.width('100%')
            Row({ space: 6 }) {
              Button('✅ 全部已汇报').fontSize(12).onClick(() => { this.doReportWrite('all'); })
              Button('⬇ 批量应用到全班').fontSize(12).onClick(() => { this.doReportBatch(); })
              Button('↺ 重置').fontSize(12).onClick(() => { this.doReportWrite('reset'); })
            }.width('100%')
          }

          if (this.tab === 7) {
            Text('硬件登记（手填 UID 绑定学号，和网页 /uuids/add 一致）')
              .fontSize(11).fontColor('#888888').width('100%')
            TextInput({ placeholder: '学号', text: this.uidSid })
              .onChange((v: string) => { this.uidSid = v; })
            TextInput({ placeholder: 'UID：12:34:56:78:9A:BC:DE', text: this.uidHex })
              .onChange((v: string) => { this.uidHex = v; })
            Button('➕ 绑定这个 UID').fontSize(13).onClick(() => { this.doBindUid(); })
            ForEach(this.uidLines, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
          }

          if (this.tab === 8) {
            Text('职位 / 考试 / 备份 / 账号').fontSize(12).fontWeight(FontWeight.Bold)
            ForEach(this.extra, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
            Text('导入备份（粘贴网页导出的 JSON，兼容 {data:{...}}，合并后整包保存）')
              .fontSize(11).fontColor('#888888').width('100%')
            TextArea({ placeholder: '粘贴备份 JSON', text: this.importText })
              .onChange((v: string) => { this.importText = v; })
              .height(80)
            Row({ space: 8 }) {
              Button('导入并保存').fontSize(12).layoutWeight(1).onClick(() => { this.doImport(); })
              Button('清空').fontSize(12).onClick(() => { this.importText = ''; })
            }
            Text('修改显示名称 / 密码（users 里按用户名定位）')
              .fontSize(11).fontColor('#888888').width('100%')
            TextInput({ placeholder: '用户名（users 的键）', text: this.username })
              .onChange((v: string) => { this.username = v; })
            TextInput({ placeholder: '新显示名称', text: this.newName })
              .onChange((v: string) => { this.newName = v; })
            Button('保存显示名称').fontSize(12).onClick(() => { this.doChangeName(); })
            TextInput({ placeholder: '当前密码', text: this.oldPass })
              .onChange((v: string) => { this.oldPass = v; })
            TextInput({ placeholder: '新密码（至少 4 位）', text: this.newPass })
              .onChange((v: string) => { this.newPass = v; })
            TextInput({ placeholder: '确认新密码', text: this.confirmPass })
              .onChange((v: string) => { this.confirmPass = v; })
            Button('保存新密码').fontSize(12).onClick(() => { this.doChangePass(); })
          }

          if (this.tab === 10) {
            Text('惩罚管理（分数低于 100 才能抽；完成时需见证人学号）')
              .fontSize(11).fontColor('#888888').width('100%')
            TextInput({ placeholder: '学号', text: this.sid })
              .onChange((v: string) => { this.sid = v; })
            Button('🎲 抽取惩罚').fontSize(13).onClick(() => { this.doDrawPun(); })
            ForEach(ClassApi.punLines(this.raw, this.sid), (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
            TextInput({ placeholder: '惩罚 ID（点上方列表里的 [id]）', text: this.punId })
              .onChange((v: string) => { this.punId = v; })
            TextInput({ placeholder: '见证人学号', text: this.witnessSid })
              .onChange((v: string) => { this.witnessSid = v; })
            Row({ space: 8 }) {
              Button('成功完成').fontSize(12).layoutWeight(1)
                .backgroundColor(this.punSuccess ? '#3478f6' : '#f2f2f2')
                .fontColor(this.punSuccess ? Color.White : '#333333')
                .onClick(() => { this.punSuccess = true; })
              Button('未能完成').fontSize(12).layoutWeight(1)
                .backgroundColor(!this.punSuccess ? '#3478f6' : '#f2f2f2')
                .fontColor(!this.punSuccess ? Color.White : '#333333')
                .onClick(() => { this.punSuccess = false; })
            }
            Button('确认完成').fontSize(13).onClick(() => { this.doCompletePun(); })
            Text('📚 惩罚池').fontSize(12).fontWeight(FontWeight.Bold)
            ForEach(this.poolLines, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
          }

          if (this.tab === 11) {
            Text('排名（个人 TOP20 / 分组均分 / 组内 / 分数分布）')
              .fontSize(11).fontColor('#888888').width('100%')
            ForEach(this.rankLines, (l: string) => {
              Text(l).fontSize(11).fontColor('#555555').width('100%').padding(6)
                .backgroundColor(Color.White).borderRadius(6)
            }, (l: string, i: number) => `${i}-${l}`)
          }

          if (this.tab === 4) {
            TextInput({ placeholder: '学号', text: this.sid })
              .onChange((v: string) => { this.sid = v; })
            Button('读取历程').fontSize(13).onClick(() => { this.loadJournal(); })
            Text(this.journalText.length > 0 ? this.journalText : '（还没有历程记录）')
              .fontSize(11).fontColor('#555555').width('100%').padding(8)
              .backgroundColor(Color.White).borderRadius(6)
            TextInput({ placeholder: '追加一段（纯文本，只能追加）', text: this.journalInput })
              .onChange((v: string) => { this.journalInput = v; })
            Button('追加').fontSize(13).onClick(() => { this.addJournal(); })
          }
        }
        .width('100%')
        .padding({ bottom: 20 })
      }
      .layoutWeight(1)
    }
    .padding(16)
    .width('100%')
    .height('100%')
    .backgroundColor('#fafafa')
  }
}
