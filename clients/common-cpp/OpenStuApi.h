// OpenStu 桌面端共用接口层（Qt6 Widgets / Windows 与 KDE 两个前端共用）
#pragma once
#include <QObject>
#include <QString>
#include <QUrl>
#include <QJsonObject>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QCryptographicHash>
#include <QStringList>
#include <QVector>
#include <QJsonValue>
#include <algorithm>

/**
 * 一项作业 = 科目 + 种类。type < 0 表示这一科没配种类，整科算一项。
 * 作业一直是按「项」布置和存储的，科目只是项的第一维。
 */
struct HwItem {
    int subject = 0;
    int type = -1;

    bool operator==(const HwItem& o) const { return subject == o.subject && type == o.type; }

    /// 选项键形如 "3:0"，没种类时是 "3:"，和网页端一致
    QString key() const {
        return type < 0 ? QString("%1:").arg(subject)
                        : QString("%1:%2").arg(subject).arg(type);
    }

    QString label(const QJsonObject& names, const QJsonObject& types) const {
        const QString sn = names.value(QString::number(subject)).toString(QString("科目%1").arg(subject));
        if (type < 0) return sn;
        const QJsonArray list = types.value(QString::number(subject)).toArray();
        const QString tn = (type < list.size()) ? list.at(type).toString()
                                                : QString("种类%1").arg(type);
        return sn + " · " + tn;
    }

    QJsonArray toJson() const {
        QJsonArray a;
        a.append(subject);
        if (type < 0) a.append(QJsonValue());   // null = 整科
        else a.append(type);
        return a;
    }

    static HwItem fromKey(const QString& key, bool* ok = nullptr) {
        const QStringList parts = key.split(':');
        bool sOk = false;
        const int s = parts.value(0).toInt(&sOk);
        if (!sOk) { if (ok) *ok = false; return HwItem(); }
        const QString raw = parts.size() > 1 ? parts.at(1) : QString();
        if (raw.isEmpty()) { if (ok) *ok = true; return HwItem{s, -1}; }
        bool tOk = false;
        const int t = raw.toInt(&tOk);
        if (!tOk) { if (ok) *ok = false; return HwItem(); }
        if (ok) *ok = true;
        return HwItem{s, t};
    }
};

/// 后端 items 兼容 number / [s,t] / {s,t} 三种写法
inline QVector<HwItem> parseHwItems(const QJsonArray& raw) {
    QVector<HwItem> out;
    for (const auto& v : raw) {
        if (v.isDouble()) { out.push_back(HwItem{v.toInt(), -1}); continue; }
        if (v.isArray()) {
            const QJsonArray a = v.toArray();
            if (a.isEmpty()) continue;
            const int s = a.at(0).toInt(-1);
            if (s < 0) continue;
            const int t = (a.size() > 1 && a.at(1).isDouble()) ? a.at(1).toInt(-1) : -1;
            out.push_back(HwItem{s, t});
            continue;
        }
        if (v.isObject()) {
            const QJsonObject o = v.toObject();
            const int s = o.contains("s") ? o.value("s").toInt(-1) : o.value("subject").toInt(-1);
            if (s < 0) continue;
            const int t = o.contains("t") ? o.value("t").toInt(-1) : o.value("type").toInt(-1);
            out.push_back(HwItem{s, t});
        }
    }
    return out;
}

/// 把科目和种类摊平成一项一项，供布置时多选
inline QVector<HwItem> flattenHwItems(const QJsonObject& names, const QJsonObject& types) {
    QVector<HwItem> out;
    QList<int> keys;
    for (auto it = names.begin(); it != names.end(); ++it) keys.push_back(it.key().toInt());
    std::sort(keys.begin(), keys.end());
    for (int s : keys) {
        const QJsonArray list = types.value(QString::number(s)).toArray();
        if (list.isEmpty()) out.push_back(HwItem{s, -1});
        else for (int i = 0; i < list.size(); ++i) out.push_back(HwItem{s, i});
    }
    return out;
}

/// 有种类配置时按项显示，否则退回科目
inline QVector<HwItem> requiredItemsOf(const QJsonObject& required) {
    const QVector<HwItem> items = parseHwItems(required.value("items").toArray());
    if (!items.isEmpty()) return items;
    QVector<HwItem> out;
    for (const auto& v : required.value("required").toArray()) out.push_back(HwItem{v.toInt(), -1});
    return out;
}

class OpenStuApi : public QObject {
    Q_OBJECT
public:
    explicit OpenStuApi(QObject* parent = nullptr);

    void setConfig(const QString& server, const QString& classId, const QString& password);
    QString server() const { return m_server; }
    QString classId() const { return m_classId; }
    bool hasConfig() const { return !m_classId.isEmpty() && !m_password.isEmpty(); }

    void fetchClasses();
    void fetchRequired(const QString& date = QString());      // 空 = 今天
    void fetchRoster();
    void fetchAllHomework();
    void submit(int studentId, int subjectId, int typeId, const QString& date = QString()); // typeId < 0 表示不分种类
    void submitItem(int studentId, const HwItem& item, const QString& date = QString());
    /// 刷卡登记：一张卡绑死一格「学号 × 科目 × 种类」，只发 uid
    void submitSwipe(const QString& uidHex);
    /// 当天「每人每项」的已交矩阵，项级表格靠它精确置灰
    void fetchItemMarks(const QString& date = QString());
    /// 布置作业：按项登记当天应交清单。dayRows 是当天真实数据（整日覆盖写库，不能丢别人的记录）
    void arrange(const QString& date, const QVector<HwItem>& items,
                 int studentCount, int subjectCount, const QJsonArray& dayRows);

    // ---- 班级数据（分数/金币/日志/分组）与初始化 ----
    void fetchClassData();
    void saveClassData(const QJsonObject& data);
    void fetchMeta();
    void initHomework(int studentCount, const QStringList& subjects,
                      const QJsonObject& types = QJsonObject(), const QString& startDate = QString());
    void fetchJournal(int studentId);
    void addJournal(int studentId, const QString& text);
    // ---- 硬件登记（UID ↔ 学号）----
    void fetchUuids();
    void addUid(const QString& uidHex, int studentId, int subjectId = -1, int typeId = -1);

signals:
    void classesReady(const QJsonArray& classes);
    void requiredReady(const QJsonObject& required);
    void rosterReady(const QJsonObject& roster);
    void homeworkReady(const QJsonObject& homework);
    void submitDone(const QJsonObject& result);
    void itemMarksReady(const QJsonObject& marks);
    void arrangeDone(bool ok, const QString& message);
    void classDataReady(const QJsonObject& data);
    void classDataSaved(bool ok, const QString& message);
    void metaReady(const QJsonObject& meta);
    void journalReady(int studentId, const QString& text);
    void uuidsReady(const QJsonObject& uuids);
    void uidAdded(bool ok, const QString& message);
    void failed(const QString& message);

private:
    QNetworkRequest makeRequest(const QString& path, bool auth) const;
    void get(const QString& path, bool auth, const QString& tag);
    void post(const QString& path, const QJsonObject& body, bool auth, const QString& tag);
    QString passwordHash() const;

    QString m_server = "https://os-stu.netlify.app";
    QString m_classId;
    QString m_password;
    QNetworkAccessManager* m_net = nullptr;
};
