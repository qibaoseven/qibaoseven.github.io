package io.qibaoseven.openstu

import android.content.Context
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Devices
import androidx.compose.material.icons.filled.EditCalendar
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * 保存配置：服务器地址、班级 ID、密码。
 * 放在 SharedPreferences，明文——和网页版一样只在本机，所以不额外加密。
 */
class Store(ctx: Context) {
    private val sp = ctx.getSharedPreferences("openstu", Context.MODE_PRIVATE)

    var server: String
        get() = sp.getString("server", "https://os-stu.netlify.app") ?: "https://os-stu.netlify.app"
        set(v) = sp.edit().putString("server", v).apply()

    var classId: String
        get() = sp.getString("class_id", "") ?: ""
        set(v) = sp.edit().putString("class_id", v).apply()

    var password: String
        get() = sp.getString("password", "") ?: ""
        set(v) = sp.edit().putString("password", v).apply()

    val configured: Boolean get() = classId.isNotEmpty() && password.isNotEmpty()

    fun applyToApi() {
        Api.server = server
        Api.classId = classId
        Api.password = password
    }
}

/** 界面状态 */
data class UiState(
    val loading: Boolean = false,
    val required: RequiredToday? = null,
    val roster: List<Student> = emptyList(),
    val marks: Map<Int, Map<Int, Boolean>> = emptyMap(),
    /** 作业配置（学生数/科目数/科目名/种类），布置作业要用 */
    val meta: org.json.JSONObject? = null,
    /** 每人每项是否已交，与 required.displayItems() 一一对应 */
    val itemMarks: Map<Int, List<Boolean>> = emptyMap(),
    val message: String? = null,
)

class MainViewModel : ViewModel() {
    var state by mutableStateOf(UiState())
        private set

    fun refresh(store: Store) {
        store.applyToApi()
        state = state.copy(loading = true, message = null)
        viewModelScope.launch {
            val req = withContext(Dispatchers.IO) { Api.required() }
            val roster = withContext(Dispatchers.IO) { Api.roster() }
            val matrix = withContext(Dispatchers.IO) { Api.todayMatrix(reqOrToday(req)) }
            val meta = withContext(Dispatchers.IO) { Api.meta() }
            val imarks = withContext(Dispatchers.IO) { Api.itemMarks(reqOrToday(req)) }
            state = when (req) {
                is Result.Err -> state.copy(loading = false, message = req.message)
                is Result.Ok -> state.copy(
                    loading = false,
                    required = req.value,
                    roster = (roster as? Result.Ok)?.value ?: state.roster,
                    marks = (matrix as? Result.Ok)?.value ?: emptyMap(),
                    meta = (meta as? Result.Ok)?.value ?: state.meta,
                    itemMarks = (imarks as? Result.Ok)?.value ?: emptyMap(),
                    message = (roster as? Result.Err)?.message,
                )
            }
        }
    }

    /** 按项登记：一项 = 科目 + 种类，跟网页端同一口径 */
    fun submit(store: Store, student: Student, item: HwItem) {
        val date = state.required?.date ?: return
        store.applyToApi()
        viewModelScope.launch {
            val r = withContext(Dispatchers.IO) { Api.submit(student.id, item.subject, date, item.type) }
            when (r) {
                is Result.Ok -> {
                    val changed = r.value.optBoolean("changed")
                    state = state.copy(message = "已登记：${student.name} ${itemLabel(item)}" +
                        if (changed) "" else "（原本已交，未重复计分）")
                    refresh(store)
                }
                is Result.Err -> state = state.copy(message = "登记失败: ${r.message}")
            }
        }
    }

    /** 刷卡登记：只发 uid，服务端按卡绑定的那一格记 */
    fun submitSwipe(store: Store, uid: String) {
        store.applyToApi()
        viewModelScope.launch {
            val r = withContext(Dispatchers.IO) { Api.submitSwipe(uid) }
            when (r) {
                is Result.Ok -> {
                    val changed = r.value.optBoolean("changed")
                    state = state.copy(message = "刷卡登记成功" +
                        if (changed) "" else "（这一项之前就交过了）")
                    refresh(store)
                }
                is Result.Err -> state = state.copy(message = "刷卡登记失败: ${r.message}")
            }
        }
    }

    /** 布置作业：把选中的项写成当天应交清单 */
    fun arrange(store: Store, date: String, items: List<HwItem>) {
        val meta = state.meta
        if (meta == null) { state = state.copy(message = "还没拿到作业配置，先刷新一下"); return }
        if (items.isEmpty()) { state = state.copy(message = "请至少选择一项作业"); return }
        store.applyToApi()
        state = state.copy(loading = true)
        viewModelScope.launch {
            val r = withContext(Dispatchers.IO) { Api.arrange(date, items, meta) }
            state = when (r) {
                is Result.Ok -> state.copy(loading = false,
                    message = "已布置 $date 的作业（${items.size} 项）")
                is Result.Err -> state.copy(loading = false, message = "布置失败: ${r.message}")
            }
            refresh(store)
        }
    }

    /** meta 摊平出的全部可选项，供布置界面多选 */
    fun allItems(): List<HwItem> {
        val req = state.required
        val names = req?.subjectNames ?: return emptyList()
        return HwItem.flatten(names, req.types)
    }

    fun itemLabel(item: HwItem): String {
        val req = state.required ?: return "科目${item.subject}"
        return item.label(req.subjectNames, req.types)
    }

    private fun reqOrToday(r: Result<RequiredToday>): String =
        (r as? Result.Ok)?.value?.date ?: java.time.LocalDate.now().toString()

    fun subjectName(id: Int): String =
        state.required?.subjectNames?.get(id) ?: "科目$id"
}

// ============================ 界面 ============================

/**
 * 配置页：一个卡片装三行输入，下面两个按钮一主一次。
 * 之前三个按钮平铺、输入框之间只有 10dp，手指容易点错。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ConfigScreen(store: Store, onDone: () -> Unit) {
    var server by remember { mutableStateOf(store.server) }
    var classId by remember { mutableStateOf(store.classId) }
    var password by remember { mutableStateOf(store.password) }
    var classes by remember { mutableStateOf<List<ClassInfo>>(emptyList()) }
    var error by remember { mutableStateOf<String?>(null) }
    var loading by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()

    Scaffold { pad ->
        Column(
            Modifier
                .fillMaxSize()
                .padding(pad)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 12.dp)
        ) {
            Spacer(Modifier.height(24.dp))
            Text("OpenStu", style = MaterialTheme.typography.displaySmall, fontWeight = FontWeight.Bold)
            Text(
                "作业登记 · 手机端",
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary
            )
            Spacer(Modifier.height(24.dp))

            ElevatedCard(shape = RoundedCornerShape(20.dp)) {
                Column(Modifier.padding(16.dp)) {
                    OutlinedTextField(
                        value = server, onValueChange = { server = it },
                        label = { Text("服务器") }, singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )
                    Spacer(Modifier.height(12.dp))
                    OutlinedTextField(
                        value = classId, onValueChange = { classId = it },
                        label = { Text("班级 ID") }, singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )
                    Spacer(Modifier.height(12.dp))
                    OutlinedTextField(
                        value = password, onValueChange = { password = it },
                        label = { Text("密码") }, singleLine = true,
                        visualTransformation = PasswordVisualTransformation(),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                        modifier = Modifier.fillMaxWidth()
                    )
                }
            }

            Spacer(Modifier.height(16.dp))
            Button(
                onClick = {
                    store.server = server.trim()
                    store.classId = classId.trim()
                    store.password = password
                    store.applyToApi()
                    onDone()
                },
                shape = RoundedCornerShape(14.dp),
                modifier = Modifier.fillMaxWidth().height(50.dp)
            ) { Text("保存并进入", style = MaterialTheme.typography.titleSmall) }

            Spacer(Modifier.height(8.dp))
            OutlinedButton(
                onClick = {
                    Api.server = server.trim()
                    loading = true
                    scope.launch {
                        when (val r = withContext(Dispatchers.IO) { Api.classes() }) {
                            is Result.Ok -> { classes = r.value; error = null }
                            is Result.Err -> error = r.message
                        }
                        loading = false
                    }
                },
                shape = RoundedCornerShape(14.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                if (loading) {
                    CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp)
                    Spacer(Modifier.width(8.dp))
                }
                Text("拉取班级列表核对 ID")
            }

            if (classes.isNotEmpty()) {
                Spacer(Modifier.height(20.dp))
                Text("服务器上的班级", fontWeight = FontWeight.SemiBold,
                    style = MaterialTheme.typography.titleSmall)
                Spacer(Modifier.height(6.dp))
                classes.forEach { c ->
                    Surface(
                        onClick = { classId = c.id },
                        shape = RoundedCornerShape(12.dp),
                        color = MaterialTheme.colorScheme.surfaceVariant.copy(alpha = .5f),
                        modifier = Modifier.fillMaxWidth().padding(vertical = 3.dp)
                    ) {
                        Column(Modifier.padding(horizontal = 14.dp, vertical = 10.dp)) {
                            Text(c.name, fontWeight = FontWeight.Medium)
                            Text(c.id, style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    }
                }
            }

            error?.let {
                Spacer(Modifier.height(12.dp))
                Text(it, color = MaterialTheme.colorScheme.error,
                    style = MaterialTheme.typography.bodySmall)
            }
            Spacer(Modifier.height(24.dp))
        }
    }
}

/** 顶部统计卡片：大数字 + 圆环 + 分科 chip */
@OptIn(androidx.compose.foundation.layout.ExperimentalLayoutApi::class)
@Composable
private fun ProgressCard(req: RequiredToday, vm: MainViewModel) {
    val p = if (req.total > 0) req.submitted.toFloat() / req.total else 0f
    ElevatedCard(shape = RoundedCornerShape(20.dp), modifier = Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text("今日已交", style = MaterialTheme.typography.labelMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Row(verticalAlignment = Alignment.Bottom) {
                        Text("${req.submitted}", style = MaterialTheme.typography.displaySmall,
                            fontWeight = FontWeight.Bold,
                            color = MaterialTheme.colorScheme.primary)
                        Text(" / ${req.total}", style = MaterialTheme.typography.titleMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(bottom = 6.dp))
                    }
                }
                Box(contentAlignment = Alignment.Center) {
                    CircularProgressIndicator(
                        progress = { p },
                        modifier = Modifier.size(64.dp),
                        strokeWidth = 7.dp,
                        trackColor = MaterialTheme.colorScheme.surfaceVariant,
                    )
                    Text("${(p * 100).toInt()}%", style = MaterialTheme.typography.labelMedium,
                        fontWeight = FontWeight.Bold)
                }
            }
            Spacer(Modifier.height(12.dp))
            // 按项列出今天应交的作业（科目 · 种类）
            FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                req.displayItems().forEach { item ->
                    AssistChip(
                        onClick = {},
                        label = { Text(vm.itemLabel(item), style = MaterialTheme.typography.labelSmall) },
                        shape = RoundedCornerShape(50),
                    )
                }
            }
        }
    }
}

/**
 * 主界面：顶栏（班级 + 刷新）、进度卡、搜索框、学生列表、底部导航。
 * 原来顶部挤了四个 TextButton，窄屏上标题会被压成两行。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun MainScreen(store: Store, vm: MainViewModel, onConfig: () -> Unit, onDevice: () -> Unit = {}, onMore: () -> Unit = {}) {
    val state = vm.state
    LaunchedEffect(Unit) { vm.refresh(store) }

    var target by remember { mutableStateOf<Student?>(null) }
    var query by remember { mutableStateOf("") }
    var showArrange by remember { mutableStateOf(false) }

    Scaffold(
        topBar = {
            TopAppBar(
                title = {
                    Column {
                        Text(store.classId, style = MaterialTheme.typography.titleMedium,
                            fontWeight = FontWeight.Bold)
                        Text(
                            state.required?.let { "${it.date} · 应交 ${it.displayItems().size} 项" }
                                ?: if (state.loading) "加载中…" else "下拉刷新试试",
                            style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant
                        )
                    }
                },
                actions = {
                    IconButton(onClick = { showArrange = true }) {
                        Icon(Icons.Filled.EditCalendar, contentDescription = "布置作业")
                    }
                    IconButton(onClick = { vm.refresh(store) }, enabled = !state.loading) {
                        if (state.loading) {
                            CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
                        } else {
                            Icon(Icons.Filled.Refresh, contentDescription = "刷新")
                        }
                    }
                    IconButton(onClick = onConfig) {
                        Icon(Icons.Filled.Settings, contentDescription = "设置")
                    }
                }
            )
        },
        bottomBar = {
            NavigationBar(containerColor = MaterialTheme.colorScheme.surface) {
                NavigationBarItem(
                    selected = true, onClick = {},
                    icon = { Icon(Icons.Filled.Home, null) }, label = { Text("今日") })
                NavigationBarItem(
                    selected = false, onClick = onDevice,
                    icon = { Icon(Icons.Filled.Devices, null) }, label = { Text("设备") })
                NavigationBarItem(
                    selected = false, onClick = onMore,
                    icon = { Icon(Icons.Filled.MoreHoriz, null) }, label = { Text("更多") })
            }
        }
    ) { pad ->
        Column(Modifier.fillMaxSize().padding(pad)) {
            state.required?.let { req ->
                ProgressCard(req, vm)
                Spacer(Modifier.height(4.dp))
            }

            OutlinedTextField(
                value = query, onValueChange = { query = it },
                placeholder = { Text("搜学号或姓名") },
                leadingIcon = { Icon(Icons.Filled.Search, null) },
                singleLine = true,
                shape = RoundedCornerShape(14.dp),
                modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp)
            )

            state.message?.let {
                Text(it, color = MaterialTheme.colorScheme.primary,
                    style = MaterialTheme.typography.bodySmall,
                    modifier = Modifier.padding(horizontal = 20.dp, vertical = 2.dp))
            }

            val shown = state.roster.filter {
                query.isBlank() || it.name.contains(query, true) || it.id.toString().contains(query)
            }

            if (shown.isEmpty() && !state.loading) {
                Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        Text("没有匹配的学生", color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(4.dp))
                        Text("检查班级 ID 或者刷新一下",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
            }

            LazyColumn(
                Modifier.fillMaxSize(),
                contentPadding = PaddingValues(horizontal = 12.dp, vertical = 4.dp),
                verticalArrangement = Arrangement.spacedBy(2.dp)
            ) {
                items(shown, key = { it.id }) { st ->
                    StudentRow(st, state, vm) { target = st }
                }
            }
        }
    }

    val t = target
    if (t != null) {
        AlertDialog(
            onDismissRequest = { target = null },
            title = { Text("${t.id} ${t.name}") },
            text = {
                Column {
                    Text("点一项作业记为已交；整科交齐的项会置灰。",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Spacer(Modifier.height(12.dp))
                    state.required?.displayItems()?.forEach { item ->
                        val idx = state.required?.displayItems()?.indexOf(item) ?: -1
                        val already = idx >= 0 && state.itemMarks[t.id]?.getOrNull(idx) == true
                        val name = vm.itemLabel(item)
                        Surface(
                            onClick = { if (!already) { target = null; vm.submit(store, t, item) } },
                            enabled = !already,
                            shape = RoundedCornerShape(12.dp),
                            color = if (already) MaterialTheme.colorScheme.surfaceVariant.copy(alpha = .5f)
                                    else MaterialTheme.colorScheme.primaryContainer.copy(alpha = .6f),
                            modifier = Modifier.fillMaxWidth().padding(vertical = 3.dp)
                        ) {
                            Row(
                                Modifier.padding(horizontal = 14.dp, vertical = 12.dp),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Text(name, modifier = Modifier.weight(1f),
                                    fontWeight = FontWeight.Medium,
                                    color = if (already) MaterialTheme.colorScheme.onSurfaceVariant
                                            else MaterialTheme.colorScheme.onPrimaryContainer)
                                if (already) {
                                    Icon(Icons.Filled.CheckCircle, null, Modifier.size(18.dp),
                                        tint = MaterialTheme.colorScheme.primary)
                                }
                            }
                        }
                    }
                }
            },
            confirmButton = { TextButton(onClick = { target = null }) { Text("关闭") } }
        )
    }

    if (showArrange) {
        ArrangeDialog(
            vm = vm,
            initialDate = state.required?.date ?: java.time.LocalDate.now().toString(),
            onDismiss = { showArrange = false },
            onConfirm = { date, items ->
                showArrange = false
                vm.arrange(store, date, items)
            }
        )
    }
}

/**
 * 布置作业：把所有「科目 · 种类」摊平成一项一项勾选，
 * 选中的项写成当天应交清单，并把这些项的提交位清 0。
 */
@Composable
private fun ArrangeDialog(
    vm: MainViewModel,
    initialDate: String,
    onDismiss: () -> Unit,
    onConfirm: (String, List<HwItem>) -> Unit,
) {
    var date by remember { mutableStateOf(initialDate) }
    val all = remember(vm.state.required) { vm.allItems() }
    val picked = remember { mutableStateListOf<HwItem>() }

    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("布置作业") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                OutlinedTextField(
                    value = date, onValueChange = { date = it },
                    label = { Text("日期 (YYYY-MM-DD)") },
                    singleLine = true, modifier = Modifier.fillMaxWidth()
                )
                Spacer(Modifier.height(12.dp))
                if (all.isEmpty()) {
                    Text("还没拿到作业配置，先刷新一下",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                } else {
                    Text("勾选今天要交的作业项（共 ${all.size} 项可选）",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Spacer(Modifier.height(6.dp))
                    all.forEach { item ->
                        Row(
                            Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp))
                                .clickable {
                                    if (picked.contains(item)) picked.remove(item) else picked.add(item)
                                }
                                .padding(horizontal = 4.dp, vertical = 2.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Checkbox(
                                checked = picked.contains(item),
                                onCheckedChange = {
                                    if (it) { if (!picked.contains(item)) picked.add(item) }
                                    else picked.remove(item)
                                }
                            )
                            Text(vm.itemLabel(item), style = MaterialTheme.typography.bodyMedium)
                        }
                    }
                }
            }
        },
        confirmButton = {
            TextButton(
                onClick = { onConfirm(date, picked.toList()) },
                enabled = picked.isNotEmpty() && date.length == 10
            ) { Text("布置 ${picked.size} 项") }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text("取消") } }
    )
}

/** 学生一行：圆形学号 + 姓名 + 科目进度条 + 完成度 */
@Composable
private fun StudentRow(st: Student, state: UiState, vm: MainViewModel, onClick: () -> Unit) {
    // 一格 = 一项作业（科目·种类），不是科目
    val items = state.required?.displayItems() ?: emptyList()
    val marks = state.itemMarks[st.id] ?: emptyList()
    val done = items.indices.count { marks.getOrNull(it) == true }
    val all = items.isNotEmpty() && done == items.size

    Row(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .background(
                if (all) MaterialTheme.colorScheme.primaryContainer.copy(alpha = .45f)
                else MaterialTheme.colorScheme.surface
            )
            .clickable(onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Box(
            Modifier
                .size(42.dp)
                .clip(CircleShape)
                .background(
                    if (all) MaterialTheme.colorScheme.primary
                    else MaterialTheme.colorScheme.surfaceVariant
                ),
            contentAlignment = Alignment.Center
        ) {
            Text(
                "${st.id}",
                style = MaterialTheme.typography.labelLarge,
                fontWeight = FontWeight.Bold,
                color = if (all) MaterialTheme.colorScheme.onPrimary
                        else MaterialTheme.colorScheme.onSurfaceVariant
            )
        }
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            Text(st.name, fontWeight = FontWeight.SemiBold,
                style = MaterialTheme.typography.titleSmall,
                maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (items.isNotEmpty()) {
                Spacer(Modifier.height(4.dp))
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    items.indices.forEach { i ->
                        val ok = marks.getOrNull(i) == true
                        Box(
                            Modifier
                                .size(width = 26.dp, height = 5.dp)
                                .clip(RoundedCornerShape(50))
                                .background(
                                    if (ok) MaterialTheme.colorScheme.primary
                                    else MaterialTheme.colorScheme.surfaceVariant
                                )
                        )
                    }
                }
            }
        }
        Spacer(Modifier.width(8.dp))
        if (all) {
            Icon(Icons.Filled.CheckCircle, contentDescription = "全部已交",
                tint = MaterialTheme.colorScheme.primary, modifier = Modifier.size(22.dp))
        } else {
            Text(
                if (items.isEmpty()) "—" else "$done/${items.size}",
                style = MaterialTheme.typography.labelLarge,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
        }
    }
}
