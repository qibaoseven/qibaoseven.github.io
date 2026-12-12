/**
 * OpenStu 鸿蒙端主界面（ArkTS / ArkUI 声明式）
 * 两个页面：连接班级（配置）、登记（今日进度 + 学生列表）
 */
import { promptAction } from '@kit.ArkUI';
import { common } from '@kit.AbilityKit';
import { Api, ClassInfo, Student, HwItem, RequiredResp, hwItemKey, hwItemLabel,
  hwItemSubject, hwItemType, flattenHwItems, requiredItems, parseHwItemKey } from '../model/Api';
import { Store } from '../model/Store';
import { MoreSheet } from './MoreSheet';

@Entry
@Component
struct Index {
  @State page: number = 0;                       // 0 = 配置页，1 = 登记页
  @State server: string = 'https://os-stu.netlify.app';
  @State classId: string = '';
  @State password: string = '';

  @State classes: ClassInfo[] = [];
  @State loading: boolean = false;
  @State message: string = '';

  @State students: Student[] = [];
  @State items: HwItem[] = [];                    // 今日应交的作业项（科目·种类）
  @State itemKeys: string[] = [];                 // 与 items 一一对应的 "科目:种类" 键，给 ForEach 用
  @State itemNames: string[] = [];                // 与 items 一一对应的显示名
  @State submitted: number = 0;
  @State total: number = 0;
  @State date: string = '';
  @State marks: Record<string, boolean[]> = {};   // 学号 → 各项是否已交（按 items 顺序）
  @State allItems: HwItem[] = [];                 // meta 摊平出的全部可选项，布置作业用
  @State allItemKeys: string[] = [];
  @State allItemNames: string[] = [];
  @State studentCount: number = 0;
  @State subjectCount: number = 0;
  @State arrangeOpen: boolean = false;
  @State arrangeDate: string = '';
  @State arrangePicked: string[] = [];            // 勾选的项键
  @State target: number = -1;                     // 当前要登记的学生下标，-1 表示未选
  @State moreOpen: boolean = false;                     // 当前要登记的学生下标，-1 表示未选
  @State query: string = '';                            // 名册搜索词

  private ctx: common.UIAbilityContext = getContext(this) as common.UIAbilityContext;

  async aboutToAppear(): Promise<void> {
    await Store.load(this.ctx);
    this.server = Api.server;
    this.classId = Api.classId;
    this.password = Api.password;
    this.page = Api.configured() ? 1 : 0;
    if (this.page === 1) {
      await this.refresh();
    }
  }

  // ---------- 数据 ----------

  async fetchClasses(): Promise<void> {
    this.loading = true;
    try {
      Api.server = this.server;
      this.classes = await Api.classes();
      if (this.classes.length === 0) {
        this.message = '没拿到班级，检查服务器地址或网络';
      }
    } catch (e) {
      this.message = (e as Error).message;
    } finally {
      this.loading = false;
    }
  }

  async refresh(): Promise<void> {
    this.loading = true;
    try {
      Api.server = this.server;
      Api.classId = this.classId;
      Api.password = this.password;

      const req = await Api.required();
      this.date = req.date;
      this.submitted = req.submitted;
      this.total = req.total;
      this.studentCount = req.studentCount;
      this.subjectCount = Object.keys(req.subjectNames).length;

      // 作业按项（科目·种类）来，不是按科目
      const items = requiredItems(req);
      const types: Record<string, string[]> = req.types ?? {};
      this.items = items;
      this.itemKeys = items.map((it: HwItem) => hwItemKey(it));
      this.itemNames = items.map((it: HwItem) => hwItemLabel(it, req.subjectNames, types));

      // 布置作业用的全部可选项
      const all = flattenHwItems(req.subjectNames, types);
      this.allItems = all;
      this.allItemKeys = all.map((it: HwItem) => hwItemKey(it));
      this.allItemNames = all.map((it: HwItem) => hwItemLabel(it, req.subjectNames, types));

      const roster = await Api.roster();
      const list: Student[] = [];
      for (const key of Object.keys(roster.students)) {
        const id = parseInt(key, 10);
        if (!isNaN(id)) list.push(new Student(id, roster.students[key]));
      }
      list.sort((a, b) => a.id - b.id);
      this.students = list;

      // 项级已交状态：一格 = 某学生的某一项作业，不是某科
      const im = await Api.itemMarks(this.date);
      this.marks = im.marks;
      this.message = '';
    } catch (e) {
      this.message = (e as Error).message;
    } finally {
      this.loading = false;
    }
  }

  dayOffset(from: string, to: string): number {
    if (from.length === 0 || to.length === 0) return -1;
    const a = new Date(from + 'T00:00:00');
    const b = new Date(to + 'T00:00:00');
    return Math.round((b.getTime() - a.getTime()) / 86400000);
  }

  /** 按项登记：一项 = 科目 + 种类，跟网页端同一口径 */
  async submit(student: Student, itemIndex: number): Promise<void> {
    this.loading = true;
    try {
      const item = this.items[itemIndex];
      const r = await Api.submit(student.id, hwItemSubject(item), this.date, hwItemType(item));
      const name = this.itemName(itemIndex);
      this.message = r.changed
        ? `已登记：${student.name} · ${name}`
        : `${student.name} · ${name} 原本已交，未重复计分`;
      promptAction.showToast({ message: this.message, duration: 2000 });
      this.target = -1;
      await this.refresh();
    } catch (e) {
      this.message = `登记失败: ${(e as Error).message}`;
      promptAction.showToast({ message: this.message, duration: 2500 });
    } finally {
      this.loading = false;
    }
  }

  itemName(index: number): string {
    return index >= 0 && index < this.itemNames.length ? this.itemNames[index] : '未知项';
  }

  itemDone(sid: number, index: number): boolean {
    const marks = this.marks[sid.toString()];
    return marks !== undefined && index < marks.length && marks[index];
  }

  /** 刷卡登记：只发 uid，服务端按卡绑定的那一格记 */
  async submitSwipe(uid: string): Promise<void> {
    this.loading = true;
    try {
      const r = await Api.submitSwipe(uid);
      this.message = r.changed ? '刷卡登记成功' : '这一项之前就交过了';
      promptAction.showToast({ message: this.message, duration: 2000 });
      await this.refresh();
    } catch (e) {
      this.message = `刷卡登记失败: ${(e as Error).message}`;
      promptAction.showToast({ message: this.message, duration: 2500 });
    } finally {
      this.loading = false;
    }
  }

  /** 布置作业：把勾选的项写成当天应交清单 */
  async arrange(): Promise<void> {
    if (this.arrangePicked.length === 0) {
      promptAction.showToast({ message: '请至少选择一项作业', duration: 2000 });
      return;
    }
    const picked: HwItem[] = [];
    for (const key of this.arrangePicked) {
      const it = parseHwItemKey(key);
      if (it !== null) picked.push(it);
    }
    this.loading = true;
    try {
      await Api.arrange(this.arrangeDate, picked, this.studentCount, this.subjectCount);
      this.message = `已布置 ${this.arrangeDate} 的作业（${picked.length} 项）`;
      promptAction.showToast({ message: this.message, duration: 2000 });
      this.arrangeOpen = false;
      this.arrangePicked = [];
      await this.refresh();
    } catch (e) {
      this.message = `布置失败: ${(e as Error).message}`;
      promptAction.showToast({ message: this.message, duration: 2500 });
    } finally {
      this.loading = false;
    }
  }

  toggleArrange(key: string): void {
    const pos = this.arrangePicked.indexOf(key);
    if (pos >= 0) {
      const next = this.arrangePicked.slice();
      next.splice(pos, 1);
      this.arrangePicked = next;
    } else {
      this.arrangePicked = this.arrangePicked.concat([key]);
    }
  }

  doneCount(student: Student): number {
    const marks = this.marks[student.id.toString()];
    if (marks === undefined) return 0;
    let n = 0;
    for (const m of marks) if (m) n++;
    return n;
  }

  @Builder
  configPage() {
    Column({ space: 12 }) {
      Text('连接班级')
        .fontSize(24)
        .fontWeight(FontWeight.Bold)
      Text('填服务器、班级 ID 和密码；点“拉取班级列表”可以按名字核对 ID。')
        .fontSize(13)
        .fontColor('#888888')

      TextInput({ text: this.server, placeholder: 'https://os-stu.netlify.app' })
        .onChange((v: string) => { this.server = v; })
        .width('100%')
      TextInput({ text: this.classId, placeholder: 'class_xxxxxxxx' })
        .onChange((v: string) => { this.classId = v; })
        .width('100%')
      TextInput({ text: this.password, placeholder: '班级密码' })
        .type(InputType.Password)
        .onChange((v: string) => { this.password = v; })
        .width('100%')

      Row({ space: 12 }) {
        Button('拉取班级列表')
          .enabled(!this.loading)
          .onClick(() => { this.fetchClasses(); })
        Button('保存并进入')
          .enabled(this.classId.length > 0 && this.password.length > 0)
          .onClick(async () => {
            await Store.save(this.ctx, this.server, this.classId, this.password);
            this.page = 1;
            await this.refresh();
          })
      }

      if (this.classes.length > 0) {
        Text('服务器上的班级（点一下填进班级 ID）').fontSize(13).fontWeight(FontWeight.Medium)
        List({ space: 6 }) {
          ForEach(this.classes, (c: ClassInfo) => {
            ListItem() {
              Column({ space: 2 }) {
                Text(c.name).fontSize(15)
                Text(c.id).fontSize(11).fontColor('#999999')
              }
              .alignItems(HorizontalAlign.Start)
              .width('100%')
            }
            .onClick(() => { this.classId = c.id; })
          }, (c: ClassInfo) => c.id)
        }
        .height(220)
      }

      if (this.message.length > 0) {
        Text(this.message).fontSize(13).fontColor('#d33')
      }
      Blank()
    }
    .padding(20)
    .width('100%')
    .height('100%')
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  teacherPage() {
    Column({ space: 10 }) {
      Row({ space: 8 }) {
        Column({ space: 2 }) {
          Text(Api.classId).fontSize(16).fontWeight(FontWeight.Bold)
          Text(this.date.length > 0
            ? `${this.date} · 应交 ${this.items.length} 项`
            : '未加载')
            .fontSize(12)
            .fontColor('#888888')
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Button('布置')
          .fontSize(13)
          .onClick(() => {
            this.arrangeDate = this.date.length > 0 ? this.date : Api.today();
            this.arrangePicked = [];
            this.arrangeOpen = true;
          })
        Button('设置')
          .fontSize(13)
          .backgroundColor('#f2f2f2')
          .fontColor('#333333')
          .onClick(() => { this.page = 0; })
        Button('更多')
          .fontSize(13)
          .backgroundColor('#f2f2f2')
          .fontColor('#333333')
          .onClick(() => { this.moreOpen = true; })
        Button('刷新')
          .fontSize(13)
          .enabled(!this.loading)
          .onClick(() => { this.refresh(); })
      }

      if (this.total > 0) {
        Column({ space: 8 }) {
          Row() {
            Column({ space: 2 }) {
              Text('今日已交').fontSize(12).fontColor('#6B7A73')
              Row({ space: 4 }) {
                Text(this.submitted.toString())
                  .fontSize(36)
                  .fontWeight(FontWeight.Bold)
                  .fontColor('#1F6F54')
                Text(`/ ${this.total}`)
                  .fontSize(14)
                  .fontColor('#88938D')
                  .margin({ bottom: 8 })
              }
              .alignItems(VerticalAlign.Bottom)
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            Text(`${this.total > 0 ? Math.round(this.submitted * 100 / this.total) : 0}%`)
              .fontSize(18)
              .fontWeight(FontWeight.Bold)
              .fontColor('#1F6F54')
          }
          .width('100%')

          Progress({ value: this.submitted, total: this.total, type: ProgressType.Linear })
            .width('100%')
            .color('#1F6F54')
            .backgroundColor('#DCE9E2')
        }
        .padding(14)
        .width('100%')
        .backgroundColor(Color.White)
        .borderRadius(18)
      }

      if (this.itemNames.length > 0) {
        Flex({ wrap: FlexWrap.Wrap }) {
          ForEach(this.itemKeys, (key: string) => {
            Text(this.itemName(this.itemKeys.indexOf(key)))
              .fontSize(12)
              .padding({ left: 10, right: 10, top: 4, bottom: 4 })
              .margin(3)
              .backgroundColor('#e8f0fe')
              .borderRadius(12)
          }, (key: string) => key)
        }
        .width('100%')
      }

      if (this.message.length > 0) {
        Text(this.message).fontSize(12).fontColor('#0a58ca')
      }

      TextInput({ text: this.query, placeholder: '搜学号或姓名' })
        .width('100%')
        .height(40)
        .borderRadius(12)
        .backgroundColor(Color.White)
        .onChange((v: string) => { this.query = v; })

      List({ space: 2 }) {
        ForEach(this.students.filter((s: Student) => this.query.length === 0
          || s.name.indexOf(this.query) >= 0
          || s.id.toString().indexOf(this.query) >= 0), (st: Student) => {
          ListItem() {
            Row({ space: 10 }) {
              Text(st.id.toString())
                .fontSize(13)
                .fontWeight(FontWeight.Bold)
                .width(36)
                .height(36)
                .textAlign(TextAlign.Center)
                .borderRadius(18)
                .backgroundColor(this.doneCount(st) === this.items.length && this.items.length > 0
                  ? '#1F6F54' : '#E6EDE8')
                .fontColor(this.doneCount(st) === this.items.length && this.items.length > 0
                  ? Color.White : '#4C6358')
              Column({ space: 4 }) {
                Text(st.name).fontSize(15).layoutWeight(1)
                if (this.items.length > 0) {
                  Row({ space: 3 }) {
                    ForEach(this.itemKeys, (key: string) => {
                      Row() {}
                      .width(20)
                      .height(4)
                      .borderRadius(2)
                      .backgroundColor(this.itemDone(st.id, this.itemKeys.indexOf(key))
                        ? '#1F6F54' : '#DCE9E2')
                    }, (key: string) => key)
                  }
                }
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Text(`${this.doneCount(st)}/${this.items.length}`)
                .fontSize(12)
                .fontColor(this.doneCount(st) === this.items.length ? '#1F6F54' : '#999999')
            }
            .width('100%')
            .padding({ top: 8, bottom: 8, left: 4, right: 4 })
          }
          .onClick(() => { this.target = this.students.indexOf(st); })
        }, (st: Student) => st.id.toString() + st.name)
      }
      .layoutWeight(1)
    }
    .padding(16)
    .width('100%')
    .height('100%')
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  subjectSheet() {
    Column({ space: 8 }) {
      Text(`${this.students[this.target].id} ${this.students[this.target].name} · 登记`)
        .fontSize(17)
        .fontWeight(FontWeight.Bold)
        .margin({ bottom: 6 })
      Text('点一项作业记为已交；已交的项会置灰。')
        .fontSize(12)
        .fontColor('#888888')
      ForEach(this.itemKeys, (key: string) => {
        Button(this.itemName(this.itemKeys.indexOf(key))
          + (this.itemDone(this.students[this.target].id, this.itemKeys.indexOf(key)) ? '（已交）' : ''))
          .width('100%')
          .enabled(!this.itemDone(this.students[this.target].id, this.itemKeys.indexOf(key)))
          .onClick(() => { this.submit(this.students[this.target], this.itemKeys.indexOf(key)); })
      }, (key: string) => key)
      Button('取消')
        .width('100%')
        .backgroundColor('#f2f2f2')
        .fontColor('#333333')
        .onClick(() => { this.target = -1; })
    }
    .padding(20)
    .width('92%')
    .backgroundColor(Color.White)
    .borderRadius(16)
    .shadow({ radius: 20, color: '#33000000', offsetY: 6 })
  }

  /**
   * 布置作业：把所有「科目 · 种类」摊平成一项一项勾选，
   * 选中的项写成当天应交清单，并把这些项的提交位清 0。
   */
  @Builder
  arrangeSheet() {
    Column({ space: 8 }) {
      Text('布置作业')
        .fontSize(17)
        .fontWeight(FontWeight.Bold)
      Text('勾选今天要交的作业项；勾选的项会记为未提交。')
        .fontSize(12)
        .fontColor('#888888')
      TextInput({ text: this.arrangeDate, placeholder: 'YYYY-MM-DD' })
        .onChange((v: string) => { this.arrangeDate = v; })
        .width('100%')
      if (this.allItemKeys.length === 0) {
        Text('还没拿到作业配置，先刷新一下').fontSize(13).fontColor('#999999')
      } else {
        List({ space: 2 }) {
          ForEach(this.allItemKeys, (key: string) => {
            ListItem() {
              Row({ space: 8 }) {
                Checkbox()
                  .select(this.arrangePicked.indexOf(key) >= 0)
                  .onChange((v: boolean) => { this.toggleArrange(key); })
                Text(this.allItemNames[this.allItemKeys.indexOf(key)])
                  .fontSize(14)
                  .layoutWeight(1)
              }
              .width('100%')
              .onClick(() => { this.toggleArrange(key); })
            }
          }, (key: string) => key)
        }
        .height(260)
        .width('100%')
      }
      Row({ space: 10 }) {
        Button('取消')
          .layoutWeight(1)
          .backgroundColor('#f2f2f2')
          .fontColor('#333333')
          .onClick(() => { this.arrangeOpen = false; })
        Button(`布置 ${this.arrangePicked.length} 项`)
          .layoutWeight(1)
          .enabled(this.arrangePicked.length > 0 && this.arrangeDate.length === 10 && !this.loading)
          .onClick(() => { this.arrange(); })
      }
      .width('100%')
    }
    .padding(20)
    .width('92%')
    .backgroundColor(Color.White)
    .borderRadius(16)
    .shadow({ radius: 20, color: '#33000000', offsetY: 6 })
  }

  build() {
    Stack() {
      Column() {
        if (this.page === 0) {
          this.configPage()
        } else {
          this.teacherPage()
        }
      }
      .width('100%')
      .height('100%')

      if (this.moreOpen) {
        MoreSheet({ onClose: () => { this.moreOpen = false; } })
      }

      if (this.page === 1 && this.arrangeOpen) {
        Column() {
          this.arrangeSheet()
        }
        .width('100%')
        .height('100%')
        .justifyContent(FlexAlign.Center)
        .backgroundColor('#66000000')
        .onClick(() => { this.arrangeOpen = false; })
      }

      if (this.page === 1 && this.target >= 0) {
        Column() {
          this.subjectSheet()
        }
        .width('100%')
        .height('100%')
        .justifyContent(FlexAlign.Center)
        .backgroundColor('#66000000')
        .onClick(() => { this.target = -1; })
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#fafafa')
  }
}
