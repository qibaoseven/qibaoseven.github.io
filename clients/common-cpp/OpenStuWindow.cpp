#include "OpenStuWindow.h"
#include "OpenStuApi.h"
#include "OpenStuMoreDialog.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QHeaderView>
#include <QProgressBar>
#include <QLabel>
#include <QPlainTextEdit>
#include <QComboBox>
#include <QSettings>
#include <QJsonArray>
#include <QDate>
#include <QGroupBox>
#include <QMessageBox>
#include <QTime>
#include <QColor>
#include <algorithm>
#include <QDialog>
#include <QListWidget>
#include <QDialogButtonBox>
#include <QCheckBox>

OpenStuWindow::OpenStuWindow(QWidget* parent) : QWidget(parent) {
    buildUi();
    m_api = new OpenStuApi(this);
    connect(m_api, &OpenStuApi::classesReady,  this, &OpenStuWindow::onClassesReady);
    connect(m_api, &OpenStuApi::requiredReady, this, &OpenStuWindow::onRequiredReady);
    connect(m_api, &OpenStuApi::rosterReady,   this, &OpenStuWindow::onRosterReady);
    connect(m_api, &OpenStuApi::homeworkReady, this, [this](const QJsonObject& o) {
        m_homework = o;
        fillTable();
    });
    connect(m_api, &OpenStuApi::submitDone, this, &OpenStuWindow::onSubmitDone);
    connect(m_api, &OpenStuApi::failed,     this, &OpenStuWindow::onFailed);
    connect(m_api, &OpenStuApi::itemMarksReady, this, &OpenStuWindow::onItemMarksReady);
    connect(m_api, &OpenStuApi::arrangeDone, this, &OpenStuWindow::onArrangeDone);
    loadSettings();
}

void OpenStuWindow::buildUi() {
    setWindowTitle("OpenStu · 交作业登记");
    resize(880, 620);

    auto* root = new QVBoxLayout(this);

    // 连接设置
    auto* box = new QGroupBox("服务器 / 班级");
    auto* form = new QFormLayout(box);
    m_server   = new QLineEdit;
    m_classId  = new QLineEdit;
    m_password = new QLineEdit;
    m_password->setEchoMode(QLineEdit::Password);
    m_server->setPlaceholderText("https://os-stu.netlify.app");
    m_classId->setPlaceholderText("class_xxxxxxxx");
    form->addRow("服务器", m_server);
    form->addRow("班级 ID", m_classId);
    form->addRow("密码", m_password);

    auto* row = new QHBoxLayout;
    m_date = new QComboBox;
    m_date->setEditable(true);
    for (int i = 0; i >= -6; --i) m_date->addItem(QDate::currentDate().addDays(i).toString("yyyy-MM-dd"));
    m_save    = new QPushButton("保存");
    m_connect = new QPushButton("连接并刷新");
    m_more = new QPushButton("更多功能");
    row->addWidget(m_more);
    m_arrange = new QPushButton("布置作业");
    row->addWidget(m_arrange);
    m_refresh = new QPushButton("刷新");
    row->addWidget(new QLabel("日期"));
    row->addWidget(m_date);
    row->addStretch();
    row->addWidget(m_save);
    row->addWidget(m_connect);
    row->addWidget(m_refresh);
    form->addRow(row);
    root->addWidget(box);

    // 状态 + 进度
    auto* statusRow = new QHBoxLayout;
    m_status = new QLabel("未连接");
    m_progress = new QProgressBar;
    m_progress->setMaximum(100);
    m_progress->setValue(0);
    statusRow->addWidget(m_status, 1);
    statusRow->addWidget(m_progress, 2);
    root->addLayout(statusRow);

    // 名册表格
    m_table = new QTableWidget;
    m_table->setSelectionBehavior(QAbstractItemView::SelectItems);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->horizontalHeader()->setStretchLastSection(true);
    root->addWidget(m_table, 1);

    // 日志
    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(200);
    m_log->setFixedHeight(110);
    root->addWidget(m_log);

    connect(m_save,    &QPushButton::clicked, this, &OpenStuWindow::onSaveSettings);
    connect(m_connect, &QPushButton::clicked, this, &OpenStuWindow::onConnect);
    connect(m_refresh, &QPushButton::clicked, this, &OpenStuWindow::refresh);
    connect(m_more, &QPushButton::clicked, this, &OpenStuWindow::onMore);
    connect(m_arrange, &QPushButton::clicked, this, &OpenStuWindow::onArrange);
    connect(m_table,   &QTableWidget::cellClicked, this, &OpenStuWindow::onCellClicked);
}

void OpenStuWindow::log(const QString& s) {
    m_log->appendPlainText(QTime::currentTime().toString("HH:mm:ss ") + s);
}

void OpenStuWindow::loadSettings() {
    QSettings st;
    m_server->setText(st.value("server", "https://os-stu.netlify.app").toString());
    m_classId->setText(st.value("class_id").toString());
    m_password->setText(st.value("password").toString());
    if (!m_classId->text().isEmpty() && !m_password->text().isEmpty())
        m_status->setText("已载入配置，点“连接并刷新”");
}

void OpenStuWindow::onSaveSettings() {
    QSettings st;
    st.setValue("server", m_server->text().trimmed());
    st.setValue("class_id", m_classId->text().trimmed());
    st.setValue("password", m_password->text());
    log("配置已保存");
}

void OpenStuWindow::onConnect() {
    onSaveSettings();
    m_api->setConfig(m_server->text(), m_classId->text(), m_password->text());
    if (!m_api->hasConfig()) {
        QMessageBox::warning(this, "缺少配置", "班级 ID 和密码都要填。");
        return;
    }
    log("连接 " + m_server->text() + " · " + m_classId->text());
    refresh();
}

void OpenStuWindow::refresh() {
    if (!m_api->hasConfig()) m_api->setConfig(m_server->text(), m_classId->text(), m_password->text());
    if (!m_api->hasConfig()) { log("还没配好，先填班级 ID 和密码"); return; }
    m_api->fetchRequired(m_date->currentText());
    m_api->fetchRoster();
    m_api->fetchAllHomework();
    m_api->fetchItemMarks(m_date->currentText());
}

QStringList OpenStuWindow::subjectNames() const {
    QStringList r;
    const QJsonObject names = m_required.value("subjectNames").toObject();
    for (const auto& s : requiredSubjects())
        r << names.value(QString::number(s)).toString(QString("科目%1").arg(s));
    return r;
}

QVector<int> OpenStuWindow::requiredSubjects() const {
    QVector<int> r;
    for (const auto& v : m_required.value("required").toArray()) r.push_back(v.toInt());
    return r;
}

QVector<HwItem> OpenStuWindow::requiredItems() const {
    return requiredItemsOf(m_required);
}

QString OpenStuWindow::itemLabel(const HwItem& item) const {
    return item.label(m_required.value("subjectNames").toObject(),
                      m_required.value("types").toObject());
}

bool OpenStuWindow::itemDone(int sid, int index) const {
    const QJsonArray row = m_itemMarks.value("marks").toObject()
                               .value(QString::number(sid)).toArray();
    return index >= 0 && index < row.size() && row.at(index).toBool();
}

/// 当天真实数据行；取不到返回空数组，布置时退化成全 0，至少不污染别人
QJsonArray OpenStuWindow::dayRowsFor(const QString& date) const {
    const QString from = m_homework.value("dateFrom").toString();
    if (from.isEmpty() || date.isEmpty()) return QJsonArray();
    const int idx = QDate::fromString(from, "yyyy-MM-dd").daysTo(QDate::fromString(date, "yyyy-MM-dd"));
    const QJsonArray data = m_homework.value("data").toArray();
    if (idx < 0 || idx >= data.size()) return QJsonArray();
    return data.at(idx).toArray();
}

void OpenStuWindow::onClassesReady(const QJsonArray& classes) {
    log(QString("服务器可达，共 %1 个班级").arg(classes.size()));
}

void OpenStuWindow::onRequiredReady(const QJsonObject& required) {
    m_required = required;
    const int submitted = required.value("submitted").toInt();
    const int total = required.value("total").toInt();
    m_progress->setMaximum(total > 0 ? total : 1);
    m_progress->setValue(submitted);
    m_status->setText(QString("%1 · 应交 %2 项 · 已交 %3/%4")
                          .arg(required.value("date").toString())
                          .arg(requiredItems().size())
                          .arg(submitted).arg(total));
    fillTable();
}

void OpenStuWindow::onRosterReady(const QJsonObject& roster) {
    m_roster = roster;
    fillTable();
}

void OpenStuWindow::fillTable() {
    // 一列 = 一项作业（科目·种类），不是科目
    const QVector<HwItem> items = requiredItems();
    const QJsonObject names = m_roster.value("students").toObject();
    if (names.isEmpty()) return;

    // 学号按数字排序
    QList<int> ids;
    for (auto it = names.begin(); it != names.end(); ++it) ids.push_back(it.key().toInt());
    std::sort(ids.begin(), ids.end());

    m_table->clear();
    m_table->setRowCount(ids.size());
    m_table->setColumnCount(2 + items.size());
    QStringList hdr{"学号", "姓名"};
    for (const auto& it : items) hdr << itemLabel(it);
    m_table->setHorizontalHeaderLabels(hdr);

    for (int r = 0; r < ids.size(); ++r) {
        const int sid = ids[r];
        m_table->setItem(r, 0, new QTableWidgetItem(QString::number(sid)));
        m_table->setItem(r, 1, new QTableWidgetItem(names.value(QString::number(sid)).toString()));

        for (int c = 0; c < items.size(); ++c) {
            const bool done = itemDone(sid, c);
            auto* item = new QTableWidgetItem(done ? "✓ 已交" : "· 未交");
            item->setTextAlignment(Qt::AlignCenter);
            item->setForeground(done ? QColor("#1a7f37") : QColor("#9a9a9a"));
            item->setData(Qt::UserRole, c);          // 存项下标，不是科目号
            m_table->setItem(r, 2 + c, item);
        }
    }
    m_table->resizeColumnsToContents();
}

void OpenStuWindow::onCellClicked(int row, int column) {
    if (column < 2) return;                       // 学号/姓名列不响应
    auto* item = m_table->item(row, column);
    if (!item) return;
    const int itemIndex = item->data(Qt::UserRole).toInt();
    const QVector<HwItem> items = requiredItems();
    if (itemIndex < 0 || itemIndex >= items.size()) return;
    const int studentId = m_table->item(row, 0)->text().toInt();

    auto* yes = new QMessageBox(QMessageBox::Question, "确认登记",
        QString("把 学号 %1 · %2 · %3 标记为已交？")
            .arg(studentId)
            .arg(m_table->item(row, 1)->text())
            .arg(m_table->horizontalHeaderItem(column)->text()),
        QMessageBox::Yes | QMessageBox::No, this);
    if (yes->exec() != QMessageBox::Yes) return;

    m_api->submitItem(studentId, items[itemIndex], m_required.value("date").toString());
}

void OpenStuWindow::onSubmitDone(const QJsonObject& result) {
    log(QString("登记成功: 学号 %1 · %2 · %3")
            .arg(result.value("student_id").toInt())
            .arg(result.value("target_date").toString())
            .arg(result.value("changed").toBool() ? "本次新登记" : "原本已交"));
    refresh();   // 重拉进度
}

void OpenStuWindow::onFailed(const QString& msg) {
    log("请求失败: " + msg);
    m_status->setText("错误: " + msg);
}

void OpenStuWindow::onItemMarksReady(const QJsonObject& marks) {
    m_itemMarks = marks;
    fillTable();
}

void OpenStuWindow::onArrangeDone(bool ok, const QString& message) {
    log(message);
    if (ok) refresh();
}

/// 布置作业：把所有「科目 · 种类」摊平成一项一项勾选，
/// 选中的项写成当天应交清单，并把这些项的提交位清 0。
void OpenStuWindow::onArrange() {
    if (!m_api->hasConfig()) { log("还没配好，先填班级 ID 和密码"); return; }

    const QJsonObject names = m_required.value("subjectNames").toObject();
    const QJsonObject types = m_required.value("types").toObject();
    const QVector<HwItem> all = flattenHwItems(names, types);
    if (all.isEmpty()) { log("还没拿到作业配置，先连接刷新一次"); return; }

    QDialog dlg(this);
    dlg.setWindowTitle("布置作业");
    dlg.resize(420, 520);
    auto* lay = new QVBoxLayout(&dlg);

    auto* dateRow = new QHBoxLayout;
    auto* dateEdit = new QComboBox;
    dateEdit->setEditable(true);
    for (int i = 0; i >= -6; --i)
        dateEdit->addItem(QDate::currentDate().addDays(i).toString("yyyy-MM-dd"));
    const QString cur = m_required.value("date").toString();
    if (!cur.isEmpty()) dateEdit->setCurrentText(cur);
    dateRow->addWidget(new QLabel("日期"));
    dateRow->addWidget(dateEdit, 1);
    lay->addLayout(dateRow);

    lay->addWidget(new QLabel(QString("勾选今天要交的作业项（共 %1 项可选）").arg(all.size())));
    auto* list = new QListWidget;
    for (const auto& it : all) {
        auto* entry = new QListWidgetItem(it.label(names, types));
        entry->setFlags(entry->flags() | Qt::ItemIsUserCheckable);
        entry->setCheckState(Qt::Unchecked);
        entry->setData(Qt::UserRole, it.key());
        list->addItem(entry);
    }
    lay->addWidget(list, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("布置");
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return;

    QVector<HwItem> picked;
    for (int i = 0; i < list->count(); ++i) {
        auto* entry = list->item(i);
        if (entry->checkState() != Qt::Checked) continue;
        bool ok = false;
        const HwItem it = HwItem::fromKey(entry->data(Qt::UserRole).toString(), &ok);
        if (ok) picked.push_back(it);
    }
    if (picked.isEmpty()) { log("请至少选择一项作业"); return; }

    const QString date = dateEdit->currentText();
    const int stuCount = m_required.value("studentCount").toInt(1);
    const int subjCount = names.size();
    m_api->arrange(date, picked, stuCount, subjCount, dayRowsFor(date));
}

void OpenStuWindow::onMore() {
    if (!m_api->hasConfig()) {
        QMessageBox::information(this, QStringLiteral("还没配置"),
                                 QStringLiteral("先在下面填好服务器 / 班级 / 密码并保存，再打开更多功能。"));
        return;
    }
    OpenStuMoreDialog dlg(m_api, m_roster, this);
    dlg.exec();
    refresh();
}
