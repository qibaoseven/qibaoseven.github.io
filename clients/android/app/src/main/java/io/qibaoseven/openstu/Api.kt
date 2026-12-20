package io.qibaoseven.openstu

import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedReader
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import javax.net.ssl.HttpsURLConnection

/** 一次接口调用的结果：成功给 JSON，失败给可读的错误串 */
sealed class Result<out T> {
    data class Ok<T>(val value: T) : Result<T>()
    data class Err(val message: String, val code: Int = 0) : Result<Nothing>()
}

data class ClassInfo(val id: String, val name: String)

/**
 * 一项作业 = 科目 + 种类。type 为 null 表示这一科没配种类，整科算一项。
 * 作业一直是按「项」布置和存储的，科目只是项的第一维。
 */
data class HwItem(val subject: Int, val type: Int? = null) {
    /** 选项值形如 "3:0"，没种类时是 "3:"，和网页端一致 */
    fun key(): String = "$subject:" + (type?.toString() ?: "")

    fun label(names: Map<Int, String>, types: Map<Int, List<String>>): String {
        val sn = names[subject] ?: "科目$subject"
        if (type == null) return sn
        val tn = types[subject]?.getOrNull(type) ?: "种类$type"
        return "$sn · $tn"
    }

    fun toJson(): JSONArray = JSONArray().put(subject).put(type ?: JSONObject.NULL)

    companion object {
        fun parseKey(value: String): HwItem? {
            val parts = value.split(":")
            val subject = parts.getOrNull(0)?.toIntOrNull() ?: return null
            val raw = parts.getOrNull(1) ?: ""
            if (raw.isEmpty()) return HwItem(subject, null)
            val type = raw.toIntOrNull() ?: return null
            return HwItem(subject, type)
        }

        /** 把 meta 里的科目和种类摊平成一项一项，供布置时多选 */
        fun flatten(names: Map<Int, String>, types: Map<Int, List<String>>): List<HwItem> {
            val out = mutableListOf<HwItem>()
            names.keys.sorted().forEach { s ->
                val list = types[s] ?: emptyList()
                if (list.isEmpty()) out.add(HwItem(s, null))
                else list.indices.forEach { out.add(HwItem(s, it)) }
            }
            return out
        }

        fun fromJson(arr: JSONArray?): List<HwItem> {
            if (arr == null) return emptyList()
            val out = mutableListOf<HwItem>()
            for (i in 0 until arr.length()) {
                val x = arr.get(i)
                when (x) {
                    is JSONArray -> {
                        val s = x.optInt(0, -1)
                        if (s < 0) continue
                        val t = if (x.length() > 1 && !x.isNull(1)) x.optInt(1, -1) else -1
                        out.add(HwItem(s, if (t < 0) null else t))
                    }
                    is JSONObject -> {
                        val s = x.optInt("s", x.optInt("subject", -1))
                        if (s < 0) continue
                        val t = x.optInt("t", x.optInt("type", -1))
                        out.add(HwItem(s, if (t < 0) null else t))
                    }
                    is Number -> out.add(HwItem(x.toInt(), null))
                }
            }
            return out
        }
    }
}

data class RequiredToday(
    val date: String,
    val subjects: List<Int>,
    /** 项级清单：真正按项布置的结果 */
    val items: List<HwItem> = emptyList(),
    val subjectNames: Map<Int, String>,
    val types: Map<Int, List<String>> = emptyMap(),
    val studentCount: Int,
    val submitted: Int,
    val total: Int,
    /** 项级统计（submitted/total 是「人×科」格子数，给固件进度条用） */
    val itemsTotal: Int = 0,
    val itemsSubmitted: Int = 0,
) {
    /** 有种类配置时按项显示，否则退回科目 */
    fun displayItems(): List<HwItem> =
        if (items.isNotEmpty()) items else subjects.map { HwItem(it, null) }
}

data class Student(val id: Int, val name: String)

/**
 * OpenStu 接口客户端。只用 HttpURLConnection + org.json，不引第三方库，
 * 免得离线构建时还要拉 okhttp/retrofit。
 */
object Api {

    var server: String = "https://os-stu.netlify.app"
    var classId: String = ""
    var password: String = ""

    fun sha256Hex(s: String): String {
        val md = MessageDigest.getInstance("SHA-256")
        return md.digest(s.toByteArray(Charsets.UTF_8)).joinToString("") { "%02x".format(it) }
    }

    private fun open(path: String, method: String, body: String?, auth: Boolean = true): Result<Pair<Int, String>> {
        return try {
            val url = URL(server.trimEnd('/') + path)
            val conn = url.openConnection() as HttpURLConnection
            conn.requestMethod = method
            conn.connectTimeout = 8000
            conn.readTimeout = 15000
            conn.setRequestProperty("Accept", "application/json")
            if (auth && classId.isNotEmpty()) {
                conn.setRequestProperty("X-Password", password)
                conn.setRequestProperty("X-Password-Hash", sha256Hex(password))
            }
            if (body != null) {
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", "application/json; charset=utf-8")
                conn.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            val code = conn.responseCode
            val text = (if (code in 200..299) conn.inputStream else conn.errorStream)
                ?.bufferedReader()?.use(BufferedReader::readText) ?: ""
            conn.disconnect()
            Result.Ok(code to text)
        } catch (e: Exception) {
            Result.Err(e.message ?: "网络错误")
        }
    }

    private fun errorText(code: Int, body: String): String {
        val prefix = "HTTP $code"
        return try {
            val o = JSONObject(body)
            val err = o.optString("error")
            val c = o.optString("code")
            buildString {
                append(prefix)
                if (err.isNotEmpty()) append(" · ").append(err)
                if (c.isNotEmpty()) append(" (").append(c).append(")")
            }
        } catch (_: Exception) { prefix }
    }

    // ---------- 具体接口 ----------

    fun classes(): Result<List<ClassInfo>> {
        val r = open("/api/classes", "GET", null, auth = false)   // 公开接口，不带鉴权头
        return when (r) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, body) = r.value
                if (code !in 200..299) return Result.Err(errorText(code, body), code)
                try {
                    val arr = JSONArray(body)
                    Result.Ok((0 until arr.length()).map {
                        val o = arr.getJSONObject(it)
                        ClassInfo(o.optString("id"), o.optString("name"))
                    })
                } catch (e: Exception) { Result.Err("返回格式异常: ${e.message}") }
            }
        }
    }

    fun roster(): Result<List<Student>> = when (val r = open("/api/class/$classId/students", "GET", null)) {
        is Result.Err -> r
        is Result.Ok -> {
            val (code, body) = r.value
            if (code !in 200..299) Result.Err(errorText(code, body), code)
            else try {
                val o = JSONObject(body).getJSONObject("students")
                val list = mutableListOf<Student>()
                val keys = o.keys()
                while (keys.hasNext()) {
                    val k = keys.next()
                    val id = k.toIntOrNull() ?: continue
                    list.add(Student(id, o.optString(k)))
                }
                Result.Ok(list.sortedBy { it.id })
            } catch (e: Exception) { Result.Err("名册解析失败: ${e.message}") }
        }
    }

    fun required(date: String? = null): Result<RequiredToday> {
        val d = date ?: java.time.LocalDate.now().toString()
        return when (val r = open("/api/class/$classId/homework/required?date=$d", "GET", null)) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, body) = r.value
                if (code !in 200..299) return Result.Err(errorText(code, body), code)
                try {
                    val o = JSONObject(body)
                    val req = o.optJSONArray("required") ?: JSONArray()
                    val namesObj = o.optJSONObject("subjectNames") ?: JSONObject()
                    val subjects = (0 until req.length()).map { req.getInt(it) }
                    val names = mutableMapOf<Int, String>()
                    val keys = namesObj.keys()
                    while (keys.hasNext()) {
                        val k = keys.next()
                        names[k.toIntOrNull() ?: continue] = namesObj.optString(k)
                    }
                    val typesObj = o.optJSONObject("types") ?: JSONObject()
                    val types = mutableMapOf<Int, List<String>>()
                    val tkeys = typesObj.keys()
                    while (tkeys.hasNext()) {
                        val k = tkeys.next()
                        val arr = typesObj.optJSONArray(k) ?: continue
                        types[k.toIntOrNull() ?: continue] = (0 until arr.length()).map { arr.optString(it) }
                    }
                    Result.Ok(
                        RequiredToday(
                            date = o.optString("date", d),
                            subjects = subjects,
                            items = HwItem.fromJson(o.optJSONArray("items")),
                            subjectNames = names,
                            types = types,
                            studentCount = o.optInt("studentCount"),
                            submitted = o.optInt("submitted"),
                            total = o.optInt("total"),
                            itemsTotal = o.optInt("itemsTotal"),
                            itemsSubmitted = o.optInt("itemsSubmitted"),
                        )
                    )
                } catch (e: Exception) { Result.Err("应交数据解析失败: ${e.message}") }
            }
        }
    }

    /** 今日每名学生每科的已交状态：Map<学号, Map<科目索引, 是否已交>> */
    fun todayMatrix(date: String): Result<Map<Int, Map<Int, Boolean>>> =
        when (val r = open("/api/class/$classId/homework", "GET", null)) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, body) = r.value
                if (code !in 200..299) Result.Err(errorText(code, body), code)
                else try {
                    val root = JSONObject(body)
                    val data = root.getJSONArray("data")
                    val from = root.optString("dateFrom")
                    val dayIdx = if (from.isEmpty()) -1 else
                        java.time.temporal.ChronoUnit.DAYS.between(
                            java.time.LocalDate.parse(from), java.time.LocalDate.parse(date)).toInt()
                    val out = mutableMapOf<Int, Map<Int, Boolean>>()
                    if (dayIdx >= 0 && dayIdx < data.length()) {
                        val day = data.getJSONArray(dayIdx)
                        for (sid in 0 until day.length()) {
                            val row = day.getJSONArray(sid)
                            val marks = mutableMapOf<Int, Boolean>()
                            for (s in 0 until row.length()) marks[s] = row.getInt(s) != 0
                            if (sid > 0) out[sid] = marks
                        }
                    }
                    Result.Ok(out)
                } catch (e: Exception) { Result.Err("作业数据解析失败: ${e.message}") }
            }
        }

    /** 绑卡：POST /uuids/add，可顺带登记学号/学科/种类 */
    fun addUid(uid: String, studentId: Int, subjectId: Int? = null,
               typeId: Int? = null, date: String? = null): Result<JSONObject> {
        val body = JSONObject().apply {
            put("uid", uid)
            put("student_id", studentId)
            if (subjectId != null) put("subject_id", subjectId)
            if (typeId != null) put("type_id", typeId)
            if (date != null) put("target_date", date)
        }
        return when (val r = open("/api/class/$classId/uuids/add", "POST", body.toString())) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code) else Result.Ok(JSONObject(text))
            }
        }
    }


    // ---------- 班级数据（分数/金币/日志/分组/汇率） ----------
    fun classData(): Result<JSONObject> = when (val r = open("/api/class/$classId", "GET", null)) {
        is Result.Err -> r
        is Result.Ok -> {
            val (code, body) = r.value
            if (code !in 200..299) Result.Err(errorText(code, body), code)
            else try { Result.Ok(JSONObject(body).getJSONObject("data")) }
            catch (e: Exception) { Result.Err("班级数据解析失败: ${e.message}") }
        }
    }

    fun saveClassData(data: JSONObject): Result<JSONObject> {
        val body = JSONObject().put("data", data)
        return when (val r = open("/api/class/$classId", "POST", body.toString())) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code) else Result.Ok(JSONObject(text))
            }
        }
    }

    fun meta(): Result<JSONObject> = when (val r = open("/api/class/$classId/homework/meta", "GET", null)) {
        is Result.Err -> r
        is Result.Ok -> {
            val (code, body) = r.value
            if (code !in 200..299) Result.Err(errorText(code, body), code) else Result.Ok(JSONObject(body))
        }
    }

    fun initHomework(studentCount: Int, subjectNames: List<String>,
                     types: Map<Int, List<String>> = emptyMap()): Result<JSONObject> {
        val names = JSONObject()
        subjectNames.forEachIndexed { i, n -> names.put(i.toString(), n) }
        val typesObj = JSONObject()
        types.forEach { (i, list) ->
            if (list.isNotEmpty()) {
                val arr = JSONArray(); list.forEach { arr.put(it) }
                typesObj.put(i.toString(), arr)
            }
        }
        val body = JSONObject()
            .put("student_count", studentCount)
            .put("subject_count", subjectNames.size)
            .put("subject_names", names)
            .put("types", typesObj)
        return when (val r = open("/api/class/$classId/homework/init", "POST", body.toString())) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code) else Result.Ok(JSONObject(text))
            }
        }
    }

    // ---------- 学生历程（v0.47 起需要班级密码，与主数据同口径） ----------
    fun journal(studentId: Int): Result<String> = when (val r = open("/api/class/$classId/journal/$studentId", "GET", null, auth = true)) {
        is Result.Err -> r
        is Result.Ok -> {
            val (code, body) = r.value
            if (code !in 200..299) Result.Err(errorText(code, body), code)
            else try { Result.Ok(JSONObject(body).optString("journal")) }
            catch (e: Exception) { Result.Err("历程解析失败: ${e.message}") }
        }
    }

    fun journalAdd(studentId: Int, content: String, operator: String?): Result<Unit> {
        val body = JSONObject().put("student_id", studentId.toString()).put("content", content)
        if (!operator.isNullOrBlank()) {
            body.put("operator_name", operator)
            body.put("operator_role", "admin")
        }
        return when (val r = open("/api/class/$classId/journal", "POST", body.toString(), auth = true)) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code) else Result.Ok(Unit)
            }
        }
    }

    // ---------- UID 字典 ----------
    fun uuids(): Result<JSONObject> = when (val r = open("/api/class/$classId/uuids", "GET", null)) {
        is Result.Err -> r
        is Result.Ok -> {
            val (code, body) = r.value
            if (code !in 200..299) Result.Err(errorText(code, body), code)
            else try { Result.Ok(JSONObject(body).optJSONObject("uuids") ?: JSONObject()) }
            catch (e: Exception) { Result.Err("UID 字典解析失败: ${e.message}") }
        }
    }

    /**
     * 当天「每人每项」的已交状态：Map<学号, 与 required.items 一一对应的 bool 列表>。
     * 项级界面靠它精确置灰，只看科目位会把没交的种类也当成已交。
     */
    fun itemMarks(date: String): Result<Map<Int, List<Boolean>>> =
        when (val r = open("/api/class/$classId/homework/items?date=$date", "GET", null)) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, body) = r.value
                if (code !in 200..299) Result.Err(errorText(code, body), code)
                else try {
                    val marksObj = JSONObject(body).optJSONObject("marks") ?: JSONObject()
                    val out = mutableMapOf<Int, List<Boolean>>()
                    val keys = marksObj.keys()
                    while (keys.hasNext()) {
                        val k = keys.next()
                        val arr = marksObj.optJSONArray(k) ?: continue
                        out[k.toIntOrNull() ?: continue] = (0 until arr.length()).map { arr.optBoolean(it) }
                    }
                    Result.Ok(out)
                } catch (e: Exception) { Result.Err("项级状态解析失败: ${e.message}") }
            }
        }

    /** 全量作业数据原始 JSON（布置作业时要先取当天真实数据，避免覆盖别人已交） */
    fun allHomework(): Result<JSONObject> =
        when (val r = open("/api/class/$classId/homework", "GET", null)) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, body) = r.value
                if (code !in 200..299) Result.Err(errorText(code, body), code)
                else try { Result.Ok(JSONObject(body)) }
                     catch (e: Exception) { Result.Err("作业数据解析失败: ${e.message}") }
            }
        }

    /**
     * 布置作业：按项（科目·种类）登记当天应交清单。
     * 后端 /day 是整日覆盖写库，所以必须先把当天所有人的真实数据取回来，
     * 只把选中科目的提交位清 0，别人的记录原样保留。
     */
    fun arrange(date: String, items: List<HwItem>, meta: JSONObject): Result<JSONObject> {
        if (items.isEmpty()) return Result.Err("请至少选择一项作业")
        val stuCount = meta.optInt("studentCount", 1).coerceAtLeast(1)
        val subjectCount = meta.optInt("subjectCount", 1).coerceAtLeast(1)
        val subjectKeys = items.map { it.subject }.toSet()

        // 先拉当天真实数据；拉不到就退化成全 0，至少不污染别人
        var dayRows: JSONArray? = null
        when (val full = allHomework()) {
            is Result.Ok -> {
                val root = full.value
                val from = root.optString("dateFrom")
                val data = root.optJSONArray("data")
                if (from.isNotEmpty() && data != null) {
                    val idx = try {
                        java.time.temporal.ChronoUnit.DAYS.between(
                            java.time.LocalDate.parse(from), java.time.LocalDate.parse(date)).toInt()
                    } catch (e: Exception) { -1 }
                    if (idx in 0 until data.length()) dayRows = data.optJSONArray(idx)
                }
            }
            is Result.Err -> {}
        }

        val dayData = JSONArray()
        for (i in 0..stuCount) {   // 0..stuCount，含 0 号哨兵行
            val src = dayRows?.optJSONArray(i)
            val row = JSONArray()
            for (s in 0 until subjectCount) {
                var v = src?.optInt(s, 0) ?: 0
                if (s in subjectKeys) v = 0   // 布置 = 记为未提交
                row.put(v)
            }
            dayData.put(row)
        }

        val reqItems = JSONArray()
        items.forEach { reqItems.put(it.toJson()) }
        val body = JSONObject()
            .put("target_date", date)
            .put("day_data", dayData)
            .put("required_items", reqItems)
        return when (val r = open("/api/class/$classId/homework/day", "POST", body.toString())) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code)
                else Result.Ok(JSONObject(text))
            }
        }
    }

    /**
     * 刷卡登记：一张卡就绑死了一格「学号 × 科目 × 种类」，
     * 只发 uid，服务端按卡自己查出该记哪一项，不用带科目和日期。
     */
    fun submitSwipe(uid: String): Result<JSONObject> {
        val body = JSONObject().put("uid", uid)
        return when (val r = open("/api/class/$classId/homework/update", "POST", body.toString())) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code)
                else Result.Ok(JSONObject(text))
            }
        }
    }

    fun submit(studentId: Int, subjectId: Int, date: String, typeId: Int? = null): Result<JSONObject> {
        val body = JSONObject().apply {
            put("student_id", studentId)
            put("target_date", date)
            put("subject_id", subjectId)
            if (typeId != null) put("type_id", typeId)
        }
        return when (val r = open("/api/class/$classId/homework/update", "POST", body.toString())) {
            is Result.Err -> r
            is Result.Ok -> {
                val (code, text) = r.value
                if (code !in 200..299) Result.Err(errorText(code, text), code)
                else Result.Ok(JSONObject(text))
            }
        }
    }
}
