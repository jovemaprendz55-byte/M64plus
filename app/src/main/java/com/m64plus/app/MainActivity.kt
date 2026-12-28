package com.m64plus.app

import android.os.Bundle
import android.util.Log
import android.content.ClipData
import android.content.ClipboardManager
import android.widget.Toast
import android.content.Intent
import android.net.Uri
import android.content.Context
import android.content.ContextWrapper
import android.content.pm.PackageManager
import android.content.pm.ActivityInfo
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.activity.compose.setContent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Collections
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.FavoriteBorder
import androidx.compose.material.icons.rounded.Home
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.SportsEsports
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.platform.LocalContext
import androidx.documentfile.provider.DocumentFile
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

private val Night = Color(0xFF090D18)
private val Panel = Color(0xFF131B2D)
private val Blue = Color(0xFF4F8CFF)
private val Violet = Color(0xFF9B72F2)
private val Muted = Color(0xFF9AA8C2)

private data class RomEntry(val name: String, val uri: String)

private fun scanRomFolder(context: Context, uri: Uri): List<RomEntry> {
    val tree = DocumentFile.fromTreeUri(context, uri) ?: return emptyList()
    val found = mutableListOf<RomEntry>()
    val pending = ArrayDeque<Pair<DocumentFile, Int>>()
    pending.add(tree to 0)
    var visited = 0
    while (pending.isNotEmpty() && visited < 5000) {
        val (directory, depth) = pending.removeFirst()
        for (file in directory.listFiles()) {
            visited++
            if (visited >= 5000) break
            if (file.isDirectory && depth < 8) {
                pending.add(file to depth + 1)
            } else if (file.isFile) {
                val extension = file.name?.substringAfterLast('.', "")?.lowercase()
                if (extension in setOf("z64", "n64", "v64")) {
                    found.add(RomEntry(file.name ?: "Arquivo N64", file.uri.toString()))
                }
            }
        }
    }
    return found.sortedBy { it.name.lowercase() }
}

class MainActivity : ComponentActivity() {
    private var gameBackAction: (() -> Unit)? = null
    private lateinit var gameBackCallback: OnBackPressedCallback

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        gameBackCallback = object : OnBackPressedCallback(false) {
            override fun handleOnBackPressed() {
                gameBackAction?.invoke()
            }
        }
        onBackPressedDispatcher.addCallback(this, gameBackCallback)
        setContent { MaterialTheme { M64plusApp() } }
    }

    fun setGameBackAction(action: (() -> Unit)?) {
        gameBackAction = action
        gameBackCallback.isEnabled = action != null
    }

    fun setGameOrientation(playing: Boolean) {
        requestedOrientation = if (playing) {
            ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
        } else {
            ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        }
        Log.i("M64plusOrientation", "setGameOrientation playing=$playing requested=$requestedOrientation")
    }
}

@Composable
private fun M64plusApp() {
    var selectedTab by remember { mutableIntStateOf(0) }
    var showRdpDiagnostic by remember { mutableStateOf(false) }
    var scannedRoms by remember { mutableStateOf<List<RomEntry>>(emptyList()) }
    var selectedGame by remember { mutableStateOf<String?>(null) }
    var selectedRomUri by remember { mutableStateOf<String?>(null) }
    var isPlaying by remember { mutableStateOf(false) }
    val tabs = listOf("Início", "Jogos", "Favoritos", "Adicionar", "Config.")
    val icons = listOf(Icons.Rounded.Home, Icons.Rounded.Collections, Icons.Rounded.Favorite, Icons.Rounded.Collections, Icons.Rounded.Settings)
    val context = LocalContext.current
    var selectedEmulationProfile by remember {
        mutableStateOf(context.getSharedPreferences("m64plus", 0).getString("emulation_profile", "vulkan") ?: "vulkan")
    }
    val activity = remember(context) {
        var current: Context = context
        var found: ComponentActivity? = null
        while (current is ContextWrapper) {
            if (current is ComponentActivity) {
                found = current
                break
            }
            current = current.baseContext
        }
        found ?: (current as? ComponentActivity)
    }
    SideEffect {
        // A sessão inteira (SurfaceView e controles Compose) deve permanecer em paisagem.
        (activity as? MainActivity)?.setGameOrientation(isPlaying)
        (activity as? MainActivity)?.setGameBackAction(
            if (isPlaying) {
                {
                    isPlaying = false
                    selectedGame = null
                    selectedRomUri = null
                    selectedTab = 0
                }
            } else null
        )
    }
    val favorites = remember {
        mutableStateListOf<String>().apply {
            addAll(context.getSharedPreferences("m64plus", 0).getStringSet("favorites", emptySet()) ?: emptySet())
        }
    }
    LaunchedEffect(favorites.toList()) {
        context.getSharedPreferences("m64plus", 0).edit()
            .putStringSet("favorites", favorites.toSet())
            .apply()
    }

    LaunchedEffect(Unit) {
        val savedFolder = context.getSharedPreferences("m64plus", 0)
            .getString("rom_folder_uri", null)
        if (savedFolder != null) {
            val result = withContext(Dispatchers.IO) {
                runCatching { scanRomFolder(context, Uri.parse(savedFolder)) }
            }
            scannedRoms = result.getOrDefault(emptyList())
        }
    }

    Surface(Modifier.fillMaxSize(), color = Night) {
        Column(if (isPlaying) Modifier.fillMaxSize() else Modifier.fillMaxSize().statusBarsPadding().navigationBarsPadding()) {
            if (showRdpDiagnostic) {
                RdpDiagnosticScreen(onBack = { showRdpDiagnostic = false })
            } else if (selectedGame != null) {
                if (isPlaying && selectedRomUri != null) {
                    GameScreen(selectedGame!!, selectedRomUri!!, selectedEmulationProfile) {
                        // SAIR deve encerrar a sessão e voltar diretamente à tela inicial.
                        isPlaying = false
                        selectedGame = null
                        selectedRomUri = null
                        selectedTab = 0
                    }
                } else {
                    GameDetailsScreen(selectedGame!!, selectedGame in favorites, scannedRoms.any { it.name == selectedGame }, selectedRomUri, selectedEmulationProfile, {
                        selectedGame = null
                        selectedRomUri = null
                        isPlaying = false
                    }, onToggleFavorite = {
                        val game = selectedGame!!
                        if (game in favorites) favorites.remove(game) else favorites.add(game)
                    }, onProfileChange = { profile ->
                        selectedEmulationProfile = profile
                        context.getSharedPreferences("m64plus", 0).edit().putString("emulation_profile", profile).apply()
                    }, onPlay = {
                        // Solicita a rotação antes de criar a SurfaceView e os controles Compose.
                        (activity as? MainActivity)?.setGameOrientation(true)
                        isPlaying = true
                    })
                }
            } else {
                when (selectedTab) {
                    0 -> HomeScreen(onOpenLibrary = { selectedTab = 1 }, onOpenSettings = { selectedTab = 4 }, onCopyLogs = { DiagnosticLogs.copyRecentLogs(context) })
                    1 -> LibraryScreen(favorites, scannedRoms,
                        onAddGames = { selectedTab = 3 },
                        onToggle = { game -> if (game in favorites) favorites.remove(game) else favorites.add(game) },
                        onOpenGame = { game ->
                            selectedGame = game
                            selectedRomUri = scannedRoms.firstOrNull { rom ->
                                rom.name.equals(game, ignoreCase = true)
                            }?.uri
                        })
                    2 -> FavoritesScreen(
                        favorites = favorites,
                        scannedRoms = scannedRoms,
                        onOpenGame = { game ->
                            selectedGame = game
                            selectedRomUri = scannedRoms.firstOrNull { it.name.equals(game, ignoreCase = true) }?.uri
                        },
                        onRemove = { game -> favorites.remove(game) }
                    )
                    3 -> GameFolderScreen(onRomsFound = { scannedRoms = it })
                    else -> EmulationSettingsScreen(
                        onBackHome = { selectedTab = 0 },
                        onOpenRdpTest = { showRdpDiagnostic = true }
                    )
                }
            }
            if (!isPlaying && !showRdpDiagnostic) {
                NavigationBar(containerColor = Color(0xFF0E1525), contentColor = Color.White) {
                    tabs.forEachIndexed { index, title ->
                        NavigationBarItem(
                            selected = selectedTab == index,
                            onClick = { selectedTab = index },
                            icon = { Icon(icons[index], contentDescription = title) },
                            label = { Text(title, fontSize = 10.sp) },
                            alwaysShowLabel = true
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun HomeScreen(onOpenLibrary: () -> Unit, onOpenSettings: () -> Unit, onCopyLogs: () -> Unit) {
    Column(Modifier.fillMaxSize().background(Night).padding(top = 22.dp)) {
        Row(
            Modifier.fillMaxWidth().padding(horizontal = 22.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                Modifier.size(42.dp).clip(RoundedCornerShape(14.dp))
                    .background(Brush.linearGradient(listOf(Blue, Violet))),
                contentAlignment = Alignment.Center
            ) {
                Icon(Icons.Rounded.SportsEsports, null, tint = Color.White, modifier = Modifier.size(25.dp))
            }
            Spacer(Modifier.width(11.dp))
            Column(Modifier.weight(1f)) {
                Text("M64plus", color = Color.White, fontSize = 21.sp, fontWeight = FontWeight.ExtraBold)
                Text("SEU UNIVERSO RETRÔ", color = Muted, fontSize = 9.sp, letterSpacing = 1.7.sp)
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Box(Modifier.clip(CircleShape).background(Panel).padding(horizontal = 13.dp, vertical = 9.dp)) {
                    Text("N64", color = Color(0xFFB7C9FF), fontSize = 11.sp, fontWeight = FontWeight.Bold)
                }
                FilledTonalIconButton(
                    onClick = onOpenSettings,
                    colors = IconButtonDefaults.filledTonalIconButtonColors(
                        containerColor = Color(0xFF263653),
                        contentColor = Color.White
                    )
                ) {
                    Icon(Icons.Rounded.Settings, contentDescription = "Abrir configurações")
                }
            }
        }

        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 22.dp)) {
            Spacer(Modifier.height(27.dp))
            Text("BEM-VINDO DE VOLTA", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
            Text("Pronto para jogar?", color = Color.White, fontSize = 29.sp, fontWeight = FontWeight.ExtraBold, letterSpacing = (-0.7).sp)
            Spacer(Modifier.height(18.dp))
            FeaturedCard(onClick = onOpenLibrary)
            Spacer(Modifier.height(12.dp))
            OutlinedButton(
                onClick = onCopyLogs,
                modifier = Modifier.fillMaxWidth(),
                shape = RoundedCornerShape(14.dp),
                colors = ButtonDefaults.outlinedButtonColors(contentColor = Color.White)
            ) {
                Text("COPIAR LOGS DO ÚLTIMO ERRO", fontWeight = FontWeight.Bold, fontSize = 11.sp)
            }
            Spacer(Modifier.height(25.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Sua coleção", color = Color.White, fontSize = 19.sp, fontWeight = FontWeight.Bold)
                Spacer(Modifier.weight(1f))
                Text("VER TODOS", modifier = Modifier.clickable { onOpenLibrary() }, color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold)
            }
            Spacer(Modifier.height(13.dp))
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                GameCard("Aventura", "Clássicos 3D", listOf(Color(0xFF174C58), Color(0xFF277D82)), "01", onOpenLibrary)
                GameCard("Corrida", "Velocidade", listOf(Color(0xFF633B69), Color(0xFFB35A73)), "02", onOpenLibrary)
                GameCard("Exploração", "Mundos abertos", listOf(Color(0xFF66502D), Color(0xFFB18A43)), "03", onOpenLibrary)
            }
            Spacer(Modifier.height(24.dp))
            Text("CONTINUE DE ONDE PAROU", color = Muted, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.6.sp)
            Spacer(Modifier.height(10.dp))
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(18.dp)).background(Panel).padding(14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    Modifier.size(48.dp).clip(RoundedCornerShape(13.dp))
                        .background(Brush.linearGradient(listOf(Color(0xFF294C83), Color(0xFF7553A8)))),
                    contentAlignment = Alignment.Center
                ) { Icon(Icons.Rounded.SportsEsports, null, tint = Color.White) }
                Spacer(Modifier.width(12.dp))
                Column(Modifier.weight(1f)) {
                    Text("Nenhum jogo recente", color = Color.White, fontWeight = FontWeight.SemiBold, fontSize = 13.sp)
                    Text("Sua atividade aparecerá aqui", color = Muted, fontSize = 11.sp)
                }
                Text("—", color = Muted, fontSize = 18.sp)
            }
        }
    }
}

@Composable
private fun FeaturedCard(onClick: () -> Unit) {
    Box(
        Modifier.fillMaxWidth().height(176.dp).clip(RoundedCornerShape(24.dp))
            .background(Brush.linearGradient(listOf(Color(0xFF182C52), Color(0xFF38265D), Color(0xFF171D37))))
            .clickable(onClick = onClick)
            .padding(20.dp)
    ) {
        Box(
            Modifier.size(138.dp).align(Alignment.CenterEnd).clip(CircleShape)
                .background(Brush.radialGradient(listOf(Color(0x665C9BFF), Color.Transparent)))
        )
        Column(Modifier.align(Alignment.CenterStart)) {
            Text("A ERA DOS CLÁSSICOS", color = Color(0xFFB9C9FF), fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp)
            Spacer(Modifier.height(7.dp))
            Text("Grandes jogos.\nMemórias infinitas.", color = Color.White, fontSize = 21.sp, fontWeight = FontWeight.ExtraBold, lineHeight = 25.sp)
            Spacer(Modifier.height(13.dp))
            Text("EXPLORE A BIBLIOTECA  →", color = Color(0xFF9DBBFF), fontSize = 9.sp, fontWeight = FontWeight.Bold)
        }
        Icon(Icons.Rounded.SportsEsports, null, tint = Color(0xAAFFFFFF), modifier = Modifier.align(Alignment.CenterEnd).padding(end = 20.dp).size(58.dp))
    }
}

@Composable
private fun GameCard(title: String, subtitle: String, colors: List<Color>, number: String, onClick: () -> Unit) {
    Column(Modifier.width(142.dp).clickable(onClick = onClick)) {
        Box(
            Modifier.fillMaxWidth().height(112.dp).clip(RoundedCornerShape(18.dp))
                .background(Brush.linearGradient(colors)).padding(12.dp)
        ) {
            Text(number, color = Color(0x77FFFFFF), fontSize = 11.sp, fontWeight = FontWeight.Bold)
            Icon(Icons.Rounded.SportsEsports, null, tint = Color(0xCCFFFFFF), modifier = Modifier.align(Alignment.Center).size(38.dp))
            Box(Modifier.align(Alignment.BottomEnd).size(22.dp).clip(CircleShape).background(Color(0x44FFFFFF)), contentAlignment = Alignment.Center) {
                Text("+", color = Color.White, fontSize = 13.sp)
            }
        }
        Spacer(Modifier.height(8.dp))
        Text(title, color = Color.White, fontSize = 13.sp, fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(subtitle, color = Muted, fontSize = 10.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}


@Composable
private fun LibraryScreen(favorites: List<String>, scannedRoms: List<RomEntry>, onAddGames: () -> Unit, onToggle: (String) -> Unit, onOpenGame: (String) -> Unit) {
    val games = scannedRoms
        .distinctBy { it.uri }
        .map { it.name to "ROM importada" }
    var query by remember { mutableStateOf("") }
    val filteredGames = games.filter { (name, _) ->
        name.contains(query.trim(), ignoreCase = true)
    }

    Column(Modifier.fillMaxSize().background(Night).padding(horizontal = 22.dp)) {
        Spacer(Modifier.height(24.dp))
        Text("M64plus", color = Blue, fontSize = 11.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Text("Sua biblioteca", color = Color.White, fontSize = 27.sp, fontWeight = FontWeight.ExtraBold)
        Text("Seus jogos de Nintendo 64", color = Muted, fontSize = 12.sp)
        Spacer(Modifier.height(14.dp))
        Button(
            onClick = onAddGames,
            modifier = Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(containerColor = Blue)
        ) {
            Icon(Icons.Rounded.Collections, contentDescription = null)
            Spacer(Modifier.width(8.dp))
            Text("ADICIONAR JOGOS", fontWeight = FontWeight.Bold, fontSize = 12.sp)
        }
        Spacer(Modifier.height(14.dp))
        OutlinedTextField(
            value = query,
            onValueChange = { query = it },
            modifier = Modifier.fillMaxWidth(),
            singleLine = true,
            placeholder = { Text("Pesquisar jogos...", color = Muted, fontSize = 13.sp) },
            colors = OutlinedTextFieldDefaults.colors(
                focusedTextColor = Color.White,
                unfocusedTextColor = Color.White,
                focusedBorderColor = Blue,
                unfocusedBorderColor = Color(0xFF34415A),
                cursorColor = Blue
            ),
            shape = RoundedCornerShape(15.dp)
        )
        Spacer(Modifier.height(14.dp))
        Text("${filteredGames.size} jogos encontrados", color = Muted, fontSize = 11.sp)
        Spacer(Modifier.height(10.dp))
        if (filteredGames.isEmpty()) {
            Column(
                Modifier.fillMaxWidth().weight(1f),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center
            ) {
                Icon(Icons.Rounded.SportsEsports, contentDescription = null, tint = Blue, modifier = Modifier.size(54.dp))
                Spacer(Modifier.height(14.dp))
                Text(
                    if (games.isEmpty()) "Sua biblioteca está vazia" else "Nenhum jogo encontrado",
                    color = Color.White,
                    fontSize = 17.sp,
                    fontWeight = FontWeight.Bold
                )
                Spacer(Modifier.height(6.dp))
                Text(
                    if (games.isEmpty()) "Adicione a pasta onde estão suas ROMs .z64, .n64 ou .v64." else "Tente pesquisar por outro nome.",
                    color = Muted,
                    fontSize = 12.sp
                )
                if (games.isEmpty()) {
                    Spacer(Modifier.height(16.dp))
                    OutlinedButton(onClick = onAddGames, shape = RoundedCornerShape(14.dp)) {
                        Text("ESCOLHER PASTA DE JOGOS")
                    }
                }
            }
        } else {
            Column(Modifier.weight(1f).verticalScroll(rememberScrollState())) {
                filteredGames.forEach { (game, genre) ->
                    Row(
                        Modifier.fillMaxWidth().padding(bottom = 10.dp)
                            .clip(RoundedCornerShape(16.dp)).background(Panel).clickable { onOpenGame(game) }.padding(14.dp),
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Box(
                            Modifier.size(58.dp).clip(RoundedCornerShape(12.dp))
                                .background(Brush.linearGradient(listOf(Blue, Violet))),
                            contentAlignment = Alignment.Center
                        ) {
                            Icon(Icons.Rounded.SportsEsports, contentDescription = null, tint = Color.White)
                        }
                        Spacer(Modifier.width(13.dp))
                        Column(Modifier.weight(1f)) {
                            Text(game, color = Color.White, fontWeight = FontWeight.Bold, fontSize = 13.sp)
                            Text("Nintendo 64 • $genre", color = Muted, fontSize = 10.sp)
                        }
                        IconButton(onClick = { onToggle(game) }) {
                            Icon(
                                if (game in favorites) Icons.Rounded.Favorite else Icons.Rounded.FavoriteBorder,
                                contentDescription = "Favoritar",
                                tint = if (game in favorites) Color(0xFFFF6B8A) else Muted
                            )
                        }
                    }
                }
                Spacer(Modifier.height(12.dp))
            }
        }
    }
}

@Composable
private fun GameDetailsScreen(game: String, isFavorite: Boolean, isImported: Boolean, romUri: String?, selectedProfile: String, onBack: () -> Unit, onToggleFavorite: () -> Unit, onProfileChange: (String) -> Unit, onPlay: () -> Unit) {
    Column(Modifier.fillMaxSize().background(Night).verticalScroll(rememberScrollState()).padding(horizontal = 22.dp)) {
        Spacer(Modifier.height(22.dp))
        TextButton(onClick = onBack, contentPadding = PaddingValues(0.dp)) {
            Text("←  VOLTAR À BIBLIOTECA", color = Blue, fontWeight = FontWeight.Bold, fontSize = 11.sp)
        }
        Spacer(Modifier.height(20.dp))
        Box(Modifier.fillMaxWidth().height(210.dp).clip(RoundedCornerShape(24.dp))
            .background(Brush.linearGradient(listOf(Color(0xFF1D4777), Color(0xFF563B82), Color(0xFF17213A)))),
            contentAlignment = Alignment.Center) {
            Icon(Icons.Rounded.SportsEsports, contentDescription = null, tint = Color.White, modifier = Modifier.size(82.dp))
        }
        Spacer(Modifier.height(22.dp))
        Text("NINTENDO 64", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Spacer(Modifier.height(6.dp))
        Text(game, color = Color.White, fontSize = 25.sp, fontWeight = FontWeight.ExtraBold, lineHeight = 30.sp)
        Spacer(Modifier.height(12.dp))
        Text(if (isImported) "Arquivo detectado pelo M64plus" else "Prévia de título da biblioteca", color = Muted, fontSize = 13.sp)
        Spacer(Modifier.height(18.dp))
        Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(Panel).padding(15.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Text("Estado", color = Muted, fontSize = 10.sp)
                Text(if (isImported) "ROM encontrada na pasta" else "Título demonstrativo", color = Color.White, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
            }
            Text("N64", color = Blue, fontSize = 14.sp, fontWeight = FontWeight.ExtraBold)
        }
        if (romUri != null) {
            Spacer(Modifier.height(12.dp))
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(Panel).padding(14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Icon(Icons.Rounded.Collections, contentDescription = null, tint = Blue)
                Spacer(Modifier.width(10.dp))
                Column {
                    Text("ARQUIVO ASSOCIADO", color = Blue, fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
                    Text("ROM vinculada a esta ficha", color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                }
            }
        }
        Spacer(Modifier.height(12.dp))
        OutlinedButton(onClick = onToggleFavorite, modifier = Modifier.fillMaxWidth(), shape = RoundedCornerShape(14.dp)) {
            Icon(if (isFavorite) Icons.Rounded.Favorite else Icons.Rounded.FavoriteBorder, contentDescription = null)
            Spacer(Modifier.width(8.dp))
            Text(if (isFavorite) "Remover dos favoritos" else "Adicionar aos favoritos")
        }
        Spacer(Modifier.height(10.dp))
        Text("PERFIL DE EMULAÇÃO", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.2.sp)
        Spacer(Modifier.height(8.dp))
        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
            FilterChip(selected = selectedProfile == "glide64", onClick = { onProfileChange("glide64") }, label = { Text("Glide64-Accurate • estável") })
            FilterChip(selected = selectedProfile == "vulkan", onClick = { onProfileChange("vulkan") }, label = { Text("Vulkan atual • ParaLLEl-RDP") })
            FilterChip(selected = selectedProfile == "vulkan_new", onClick = { onProfileChange("vulkan_new") }, label = { Text("Novo Vulkan • experimental") })
        }
        Spacer(Modifier.height(10.dp))
        Button(onClick = onPlay, modifier = Modifier.fillMaxWidth(), enabled = romUri != null, shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(disabledContainerColor = Color(0xFF26334D))) {
            Text(if (romUri == null) "ROM NÃO ASSOCIADA" else when (selectedProfile) { "glide64" -> "INICIAR JOGO • GLIDE64"; "vulkan_new" -> "INICIAR JOGO • NOVO VULKAN"; else -> "INICIAR JOGO • VULKAN" }, color = if (romUri != null) Color.White else Muted, fontSize = 11.sp, fontWeight = FontWeight.Bold)
        }
        Spacer(Modifier.height(14.dp))
        Text(when (selectedProfile) { "glide64" -> "Perfil Glide64-Accurate. Mantido separado do renderizador Vulkan."; "vulkan_new" -> "Novo perfil experimental isolado. Nesta primeira etapa ele usa a ponte Vulkan existente com pastas próprias; o renderizador independente será desenvolvido nas próximas etapas."; else -> "Perfil Vulkan atual: ParaLLEl-RDP. Mantido para comparação com o novo perfil." }, color = Muted, fontSize = 11.sp, lineHeight = 17.sp)
        Spacer(Modifier.height(24.dp))
    }
}

@Composable
private fun FavoritesScreen(
    favorites: List<String>,
    scannedRoms: List<RomEntry>,
    onOpenGame: (String) -> Unit,
    onRemove: (String) -> Unit
) {
    val availableFavorites = favorites.filter { favorite ->
        scannedRoms.any { it.name.equals(favorite, ignoreCase = true) }
    }

    Column(Modifier.fillMaxSize().background(Night).padding(22.dp)) {
        Spacer(Modifier.height(24.dp))
        Text("M64plus", color = Blue, fontSize = 11.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Text("Seus favoritos", color = Color.White, fontSize = 27.sp, fontWeight = FontWeight.ExtraBold)
        Text(availableFavorites.size.toString() + " jogos salvos", color = Muted, fontSize = 12.sp)
        Spacer(Modifier.height(18.dp))
        if (availableFavorites.isEmpty()) {
            Text("Nenhum favorito disponível. Adicione jogos à biblioteca e favorite-os.", color = Muted, fontSize = 13.sp)
        } else {
            availableFavorites.forEach { game ->
                Row(
                    Modifier.fillMaxWidth().padding(bottom = 10.dp)
                        .clip(RoundedCornerShape(15.dp)).background(Panel)
                        .clickable { onOpenGame(game) }.padding(14.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Icon(Icons.Rounded.SportsEsports, contentDescription = null, tint = Blue)
                    Spacer(Modifier.width(12.dp))
                    Text(game, color = Color.White, modifier = Modifier.weight(1f), fontSize = 12.sp, fontWeight = FontWeight.Bold)
                    IconButton(onClick = { onRemove(game) }) {
                        Icon(Icons.Rounded.Favorite, contentDescription = "Remover dos favoritos", tint = Color(0xFFFF6B8A))
                    }
                }
            }
        }
    }
}

@Composable
private fun GameFolderScreen(onRomsFound: (List<RomEntry>) -> Unit) {
    val context = LocalContext.current
    val preferences = remember { context.getSharedPreferences("m64plus", 0) }
    var folderUriText by remember { mutableStateOf(preferences.getString("rom_folder_uri", null)) }
    var romFiles by remember { mutableStateOf<List<RomEntry>>(emptyList()) }
    var scanVersion by remember { mutableIntStateOf(0) }
    var folderName by remember { mutableStateOf("Nenhuma pasta selecionada") }
    var scanMessage by remember { mutableStateOf("Escolha a pasta onde você guarda seus jogos de Nintendo 64.") }

    var vulkanCapabilities by remember { mutableIntStateOf(-1) }
    LaunchedEffect(Unit) {
        vulkanCapabilities = withContext(Dispatchers.IO) {
            runCatching { VulkanProbe().nativeGetCapabilities() }.getOrDefault(0)
        }
    }
    val hasVulkan11 = vulkanCapabilities and 0x01 != 0
    val has8BitStorage = vulkanCapabilities and 0x02 != 0
    val has16BitStorage = vulkanCapabilities and 0x04 != 0
    val hasExternalHost = vulkanCapabilities and 0x08 != 0
    val hasShaderInt8 = vulkanCapabilities and 0x10 != 0
    val hasSubgroupOps = vulkanCapabilities and 0x20 != 0
    val hasComputeSubgroup = vulkanCapabilities and 0x40 != 0
    val hasSubgroupSizeControl = vulkanCapabilities and 0x80 != 0
    val subgroupSize = (vulkanCapabilities ushr 8) and 0xFF
    val subgroupTileBinningCandidate = hasSubgroupOps && hasComputeSubgroup &&
        hasSubgroupSizeControl && subgroupSize in 32..64


    LaunchedEffect(folderUriText, scanVersion) {
        if (folderUriText != null) {
            val uri = Uri.parse(folderUriText)
            folderName = DocumentFile.fromTreeUri(context, uri)?.name ?: "Pasta selecionada"
            val result = withContext(Dispatchers.IO) {
                runCatching { scanRomFolder(context, uri) }
            }
            if (result.isSuccess) {
                romFiles = result.getOrDefault(emptyList())
                onRomsFound(romFiles)
                scanMessage = if (romFiles.isEmpty()) {
                    "Nenhum arquivo .z64, .n64 ou .v64 encontrado nesta pasta."
                } else {
                    "${romFiles.size} arquivo(s) de jogo encontrado(s)."
                }
            } else {
                romFiles = emptyList()
                onRomsFound(emptyList())
                scanMessage = "Não foi possível acessar esta pasta. Selecione-a novamente."
                folderName = "Acesso à pasta indisponível"
            }
        } else {
            romFiles = emptyList()
            onRomsFound(emptyList())
        }
    }

    val folderPicker = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocumentTree()
    ) { uri ->
        if (uri != null) {
            val flags = Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION
            runCatching { context.contentResolver.takePersistableUriPermission(uri, flags) }
            preferences.edit().putString("rom_folder_uri", uri.toString()).apply()
            folderUriText = uri.toString()
            scanMessage = "Pasta selecionada. Procurando jogos..."
        }
    }

    Column(
        Modifier.fillMaxSize().background(Night).verticalScroll(rememberScrollState())
            .padding(horizontal = 22.dp)
    ) {
        Spacer(Modifier.height(24.dp))
        Text("M64plus", color = Blue, fontSize = 11.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Text("Pasta de jogos", color = Color.White, fontSize = 27.sp, fontWeight = FontWeight.ExtraBold)
        Text("Encontre seus arquivos de Nintendo 64", color = Muted, fontSize = 12.sp)
        Spacer(Modifier.height(16.dp))
        Column(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(18.dp)).background(Panel).padding(16.dp)
        ) {
            Text("RENDERIZADOR GRÁFICO", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp)
            Spacer(Modifier.height(8.dp))
            Text("ParaLLEl-RDP • Vulkan", color = Color.White, fontSize = 15.sp, fontWeight = FontWeight.Bold)
            Spacer(Modifier.height(6.dp))
            Text(
                when {
                    vulkanCapabilities < 0 -> "Verificando a GPU e os recursos Vulkan..."
                    !hasVulkan11 -> "Vulkan 1.1 não foi confirmado neste aparelho. O ParaLLEl-RDP pode não funcionar."
                    !has8BitStorage || !has16BitStorage -> "Vulkan 1.1 detectado, mas os recursos de armazenamento 8/16-bit necessários não foram confirmados."
                    hasExternalHost -> "Recursos Vulkan principais detectados, incluindo memória externa de host. Ainda falta validar a inicialização real do renderizador."
                    else -> "Recursos Vulkan principais detectados. Sem external memory host, o ParaLLEl-RDP pode usar um caminho alternativo mais lento."
                },
                color = if (hasVulkan11 && has8BitStorage && has16BitStorage) Color(0xFF83D6A5) else Color(0xFFFFB36B),
                fontSize = 12.sp,
                lineHeight = 18.sp
            )
            Spacer(Modifier.height(6.dp))
            Text(
                "8-bit storage: ${if (has8BitStorage) "OK" else "não detectado"}  •  16-bit storage: ${if (has16BitStorage) "OK" else "não detectado"}  •  external memory host: ${if (hasExternalHost) "OK" else "ausente (fallback mais lento)"}",
                color = Muted,
                fontSize = 10.sp,
                lineHeight = 15.sp
            )
            Spacer(Modifier.height(8.dp))
            Text("DIAGNÓSTICO DE COMPUTAÇÃO", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
            Spacer(Modifier.height(4.dp))
            Text(
                "Subgroup informado pelo driver: ${if (subgroupSize > 0) subgroupSize.toString() + " lanes" else "não disponível"}",
                color = Color.White, fontSize = 11.sp
            )
            Text(
                "Operações ballot/basic/vote/arithmetic: ${if (hasSubgroupOps) "suportadas" else "não confirmadas"}",
                color = Muted, fontSize = 10.sp
            )
            Text(
                "Subgrupos em compute: ${if (hasComputeSubgroup) "suportados" else "não confirmados"}  •  shaderInt8: ${if (hasShaderInt8) "suportado" else "não confirmado"}",
                color = Muted, fontSize = 10.sp, lineHeight = 15.sp
            )
            Text(
                "Tile binning por subgrupo: " + when {
                    vulkanCapabilities < 0 -> "verificando"
                    subgroupTileBinningCandidate -> "hardware compatível (ainda depende da ativação no renderizador)"
                    else -> "requisitos não confirmados; caminho alternativo provável"
                },
                color = if (subgroupTileBinningCandidate) Color(0xFF83D6A5) else Color(0xFFFFB36B),
                fontSize = 10.sp, lineHeight = 15.sp
            )
        }
        Spacer(Modifier.height(16.dp))
        Column(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(18.dp)).background(Panel).padding(16.dp)
        ) {
            Text("LOCALIZAÇÃO", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp)
            Spacer(Modifier.height(8.dp))
            Text(folderName, color = Color.White, fontSize = 15.sp, fontWeight = FontWeight.Bold)
            Spacer(Modifier.height(6.dp))
            Text(scanMessage, color = Muted, fontSize = 12.sp, lineHeight = 18.sp)
            Spacer(Modifier.height(14.dp))
            OutlinedButton(
                onClick = { scanVersion++ },
                modifier = Modifier.fillMaxWidth(),
                colors = ButtonDefaults.outlinedButtonColors(contentColor = Color.White),
                shape = RoundedCornerShape(13.dp),
                enabled = folderUriText != null
            ) {
                Text("Atualizar lista de jogos")
            }
            Spacer(Modifier.height(8.dp))
            Button(
                onClick = { folderPicker.launch(null) },
                modifier = Modifier.fillMaxWidth(),
                colors = ButtonDefaults.buttonColors(containerColor = Blue),
                shape = RoundedCornerShape(13.dp)
            ) {
                Text(if (folderUriText == null) "Escolher pasta" else "Alterar pasta", color = Color.White)
            }
        }
        Spacer(Modifier.height(20.dp))
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Jogos encontrados", color = Color.White, fontSize = 18.sp, fontWeight = FontWeight.Bold)
            Spacer(Modifier.weight(1f))
            Text(romFiles.size.toString(), color = Blue, fontSize = 13.sp, fontWeight = FontWeight.Bold)
        }
        Spacer(Modifier.height(12.dp))
        if (romFiles.isEmpty()) {
            Text("Os arquivos compatíveis encontrados na pasta aparecerão aqui.", color = Muted, fontSize = 12.sp)
        } else {
            romFiles.forEach { rom ->
                Row(
                    Modifier.fillMaxWidth().padding(bottom = 9.dp).clip(RoundedCornerShape(14.dp))
                        .background(Panel).padding(14.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Icon(Icons.Rounded.SportsEsports, contentDescription = null, tint = Blue)
                    Spacer(Modifier.width(12.dp))
                    Text(
                        rom.name,
                        color = Color.White,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold,
                        modifier = Modifier.weight(1f)
                    )
                }
            }
        }
        Spacer(Modifier.height(18.dp))
        Text(
            "Selecione uma pasta com suas ROMs .z64, .n64 ou .v64. Os jogos encontrados aparecerão na biblioteca.",
            color = Muted,
            fontSize = 10.sp,
            lineHeight = 16.sp
        )
        Spacer(Modifier.height(18.dp))
    }
}

@Composable
private fun SimpleSection(title: String, description: String) {
    Column(
        Modifier.fillMaxSize().background(Night).padding(24.dp),
        verticalArrangement = Arrangement.Center
    ) {
        Text("M64plus", color = Blue, fontSize = 12.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Spacer(Modifier.height(12.dp))
        Text(title, color = Color.White, fontSize = 28.sp, fontWeight = FontWeight.ExtraBold)
        Spacer(Modifier.height(8.dp))
        Text(description, color = Muted, fontSize = 14.sp, lineHeight = 21.sp)
    }
}

@Composable
private fun EmulationSettingsScreen(onBackHome: () -> Unit, onOpenRdpTest: () -> Unit) {
    val context = LocalContext.current
    val preferences = remember { context.getSharedPreferences("m64plus", 0) }
    var selectedProfile by remember {
        mutableStateOf(preferences.getString("emulation_profile", "vulkan") ?: "vulkan")
    }

    fun chooseProfile(profile: String) {
        selectedProfile = profile
        preferences.edit()
            .putString("emulation_profile", profile)
            .putBoolean("glide64_test_pending", false)
            .apply()
    }

    Column(
        Modifier.fillMaxSize().background(Night)
            .verticalScroll(rememberScrollState()).padding(horizontal = 22.dp)
    ) {
        Spacer(Modifier.height(24.dp))
        Text("M64plus", color = Blue, fontSize = 11.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Text("Configurações", color = Color.White, fontSize = 27.sp, fontWeight = FontWeight.ExtraBold)
        Text("Escolha o perfil gráfico usado pelos jogos", color = Muted, fontSize = 12.sp)
        Spacer(Modifier.height(20.dp))

        Text("PERFIS DE EMULAÇÃO", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp)
        Spacer(Modifier.height(10.dp))

        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(Panel)
                .clickable { chooseProfile("vulkan") }.padding(16.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            RadioButton(
                selected = selectedProfile == "vulkan",
                onClick = { chooseProfile("vulkan") },
                colors = RadioButtonDefaults.colors(selectedColor = Blue, unselectedColor = Muted)
            )
            Spacer(Modifier.width(8.dp))
            Column(Modifier.weight(1f)) {
                Text("Vulkan • ParaLLEl-RDP", color = Color.White, fontSize = 14.sp, fontWeight = FontWeight.Bold)
                Text("Renderizador Vulkan integrado.", color = Muted, fontSize = 11.sp, lineHeight = 16.sp)
            }
            if (selectedProfile == "vulkan") {
                Text("SELECIONADO", color = Color(0xFF83D6A5), fontSize = 9.sp, fontWeight = FontWeight.Bold)
            }
        }

        Spacer(Modifier.height(10.dp))
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(Panel)
                .clickable { chooseProfile("vulkan_new") }.padding(16.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            RadioButton(
                selected = selectedProfile == "vulkan_new",
                onClick = { chooseProfile("vulkan_new") },
                colors = RadioButtonDefaults.colors(selectedColor = Blue, unselectedColor = Muted)
            )
            Spacer(Modifier.width(8.dp))
            Column(Modifier.weight(1f)) {
                Text("Novo Vulkan • experimental", color = Color.White, fontSize = 14.sp, fontWeight = FontWeight.Bold)
                Text("Perfil novo com armazenamento separado. Renderizador independente em desenvolvimento.", color = Muted, fontSize = 11.sp, lineHeight = 16.sp)
            }
            if (selectedProfile == "vulkan_new") {
                Text("SELECIONADO", color = Color(0xFF83D6A5), fontSize = 9.sp, fontWeight = FontWeight.Bold)
            }
        }

        Spacer(Modifier.height(10.dp))
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(Panel)
                .clickable { chooseProfile("glide64") }.padding(16.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            RadioButton(
                selected = selectedProfile == "glide64",
                onClick = { chooseProfile("glide64") },
                colors = RadioButtonDefaults.colors(selectedColor = Color(0xFF83D6A5), unselectedColor = Muted)
            )
            Spacer(Modifier.width(8.dp))
            Column(Modifier.weight(1f)) {
                Text("Glide64-Accurate", color = Color.White, fontSize = 14.sp, fontWeight = FontWeight.Bold)
                Text("Plugin Glide64-Accurate. Será usado ao iniciar os jogos quando este perfil estiver selecionado.", color = Muted, fontSize = 11.sp, lineHeight = 16.sp)
            }
            if (selectedProfile == "glide64") {
                Text("SELECIONADO", color = Color(0xFF83D6A5), fontSize = 9.sp, fontWeight = FontWeight.Bold)
            }
        }

        Spacer(Modifier.height(16.dp))
        Text(
            "O perfil escolhido fica salvo e será aplicado na próxima vez que você abrir um jogo. Você pode alternar entre Vulkan atual, Novo Vulkan experimental e Glide64-Accurate.",
            color = Muted, fontSize = 11.sp, lineHeight = 17.sp
        )
        Spacer(Modifier.height(20.dp))
        OutlinedButton(
            onClick = onOpenRdpTest,
            modifier = Modifier.fillMaxWidth().height(48.dp),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Color.White)
        ) {
            Text("TESTAR RENDERIZADOR RDP AUTORAL", fontWeight = FontWeight.Bold, fontSize = 11.sp)
        }
        Spacer(Modifier.height(10.dp))
        Button(
            onClick = onBackHome,
            modifier = Modifier.fillMaxWidth().height(50.dp),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(containerColor = Blue)
        ) {
            Icon(Icons.Rounded.Home, contentDescription = null)
            Spacer(Modifier.width(8.dp))
            Text("VOLTAR PARA A TELA INICIAL", fontWeight = FontWeight.Bold, fontSize = 12.sp)
        }
        Spacer(Modifier.height(24.dp))
    }
}
