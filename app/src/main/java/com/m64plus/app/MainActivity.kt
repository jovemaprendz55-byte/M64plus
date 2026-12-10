package com.m64plus.app

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Collections
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.Home
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.SportsEsports
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

private val Night = Color(0xFF090D18)
private val Panel = Color(0xFF131B2D)
private val PanelLight = Color(0xFF1B2740)
private val Blue = Color(0xFF4F8CFF)
private val Violet = Color(0xFF9B72F2)
private val Muted = Color(0xFF9AA8C2)

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            MaterialTheme {
                M64plusApp()
            }
        }
    }
}

@Composable
private fun M64plusApp() {
    var selectedTab by remember { mutableIntStateOf(0) }
    val tabs = listOf("Início", "Jogos", "Favoritos", "Ajustes")
    val icons = listOf(
        Icons.Rounded.Home,
        Icons.Rounded.Collections,
        Icons.Rounded.Favorite,
        Icons.Rounded.Settings
    )

    Surface(modifier = Modifier.fillMaxSize(), color = Night) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .navigationBarsPadding()
        ) {
            when (selectedTab) {
                0 -> HomeScreen()
                1 -> SimpleSection("Sua biblioteca", "Seus jogos aparecerão aqui quando adicionarmos a biblioteca.")
                2 -> SimpleSection("Seus favoritos", "Marque seus jogos preferidos para encontrá-los rapidamente.")
                else -> SimpleSection("Configurações", "Personalização visual e preferências do M64plus.")
            }

            NavigationBar(
                containerColor = Color(0xFF0E1525),
                contentColor = Color.White
            ) {
                tabs.forEachIndexed { index, title ->
                    NavigationBarItem(
                        selected = selectedTab == index,
                        onClick = { selectedTab = index },
                        icon = { Icon(icons[index], contentDescription = title) },
                        label = { Text(title, fontSize = 10.sp) }
                    )
                }
            }
        }
    }
}

@Composable
private fun HomeScreen() {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Night)
            .padding(top = 22.dp)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 22.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .size(42.dp)
                    .clip(RoundedCornerShape(14.dp))
                    .background(Brush.linearGradient(listOf(Blue, Violet))),
                contentAlignment = Alignment.Center
            ) {
                Icon(
                    Icons.Rounded.SportsEsports,
                    contentDescription = null,
                    tint = Color.White,
                    modifier = Modifier.size(25.dp)
                )
            }
            Spacer(Modifier.width(11.dp))
            Column(modifier = Modifier.weight(1f)) {
                Text("M64plus", color = Color.White, fontSize = 21.sp, fontWeight = FontWeight.ExtraBold)
                Text("SEU UNIVERSO RETRÔ", color = Muted, fontSize = 9.sp, letterSpacing = 1.7.sp)
            }
            Box(
                modifier = Modifier
                    .clip(CircleShape)
                    .background(Panel)
                    .padding(horizontal = 13.dp, vertical = 9.dp)
            ) {
                Text("N64", color = Color(0xFFB7C9FF), fontSize = 11.sp, fontWeight = FontWeight.Bold)
            }
        }

        Column(
            modifier = Modifier
                .weight(1f)
                .horizontalScroll(rememberScrollState(), enabled = false)
                .padding(horizontal = 22.dp)
        ) {
            Spacer(Modifier.height(27.dp))
            Text("BEM-VINDO DE VOLTA", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
            Text(
                "Pronto para jogar?",
                color = Color.White,
                fontSize = 29.sp,
                fontWeight = FontWeight.ExtraBold,
                letterSpacing = (-0.7).sp
            )
            Spacer(Modifier.height(18.dp))
            FeaturedCard()
            Spacer(Modifier.height(25.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Sua coleção", color = Color.White, fontSize = 19.sp, fontWeight = FontWeight.Bold)
                Spacer(Modifier.weight(1f))
                Text("VER TODOS", color = Blue, fontSize = 10.sp, fontWeight = FontWeight.Bold)
            }
            Spacer(Modifier.height(13.dp))
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                GameCard("Aventura", "Clássicos 3D", listOf(Color(0xFF174C58), Color(0xFF277D82)), "01")
                GameCard("Corrida", "Velocidade", listOf(Color(0xFF633B69), Color(0xFFB35A73)), "02")
                GameCard("Exploração", "Mundos abertos", listOf(Color(0xFF66502D), Color(0xFFB18A43)), "03")
            }
            Spacer(Modifier.height(24.dp))
            Text("CONTINUE DE ONDE PAROU", color = Muted, fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.6.sp)
            Spacer(Modifier.height(10.dp))
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(18.dp))
                    .background(Panel)
                    .padding(14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    modifier = Modifier
                        .size(48.dp)
                        .clip(RoundedCornerShape(13.dp))
                        .background(Brush.linearGradient(listOf(Color(0xFF294C83), Color(0xFF7553A8)))),
                    contentAlignment = Alignment.Center
                ) {
                    Icon(Icons.Rounded.SportsEsports, null, tint = Color.White)
                }
                Spacer(Modifier.width(12.dp))
                Column(modifier = Modifier.weight(1f)) {
                    Text("Nenhum jogo recente", color = Color.White, fontWeight = FontWeight.SemiBold, fontSize = 13.sp)
                    Text("Sua atividade aparecerá aqui", color = Muted, fontSize = 11.sp)
                }
                Text("—", color = Muted, fontSize = 18.sp)
            }
            Spacer(Modifier.height(20.dp))
        }
    }
}

@Composable
private fun FeaturedCard() {
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .height(176.dp)
            .clip(RoundedCornerShape(24.dp))
            .background(
                Brush.linearGradient(
                    colors = listOf(Color(0xFF182C52), Color(0xFF38265D), Color(0xFF171D37))
                )
            )
            .padding(20.dp)
    ) {
        Box(
            modifier = Modifier
                .size(138.dp)
                .align(Alignment.CenterEnd)
                .clip(CircleShape)
                .background(Brush.radialGradient(listOf(Color(0x665C9BFF), Color.Transparent)))
        )
        Column(modifier = Modifier.align(Alignment.CenterStart)) {
            Text("A ERA DOS CLÁSSICOS", color = Color(0xFFB9C9FF), fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp)
            Spacer(Modifier.height(7.dp))
            Text("Grandes jogos.\nMemórias infinitas.", color = Color.White, fontSize = 21.sp, fontWeight = FontWeight.ExtraBold, lineHeight = 25.sp)
            Spacer(Modifier.height(13.dp))
            Text("EXPLORE A BIBLIOTECA  →", color = Color(0xFF9DBBFF), fontSize = 9.sp, fontWeight = FontWeight.Bold)
        }
        Icon(
            Icons.Rounded.SportsEsports,
            contentDescription = null,
            tint = Color(0xAAFFFFFF),
            modifier = Modifier
                .align(Alignment.CenterEnd)
                .padding(end = 20.dp)
                .size(58.dp)
        )
    }
}

@Composable
private fun GameCard(title: String, subtitle: String, colors: List<Color>, number: String) {
    Column(modifier = Modifier.width(142.dp)) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(112.dp)
                .clip(RoundedCornerShape(18.dp))
                .background(Brush.linearGradient(colors))
                .padding(12.dp)
        ) {
            Text(number, color = Color(0x77FFFFFF), fontSize = 11.sp, fontWeight = FontWeight.Bold)
            Icon(
                Icons.Rounded.SportsEsports,
                contentDescription = null,
                tint = Color(0xCCFFFFFF),
                modifier = Modifier.align(Alignment.Center).size(38.dp)
            )
            Box(
                modifier = Modifier
                    .align(Alignment.BottomEnd)
                    .size(22.dp)
                    .clip(CircleShape)
                    .background(Color(0x44FFFFFF)),
                contentAlignment = Alignment.Center
            ) {
                Text("＋", color = Color.White, fontSize = 13.sp)
            }
        }
        Spacer(Modifier.height(8.dp))
        Text(title, color = Color.White, fontSize = 13.sp, fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(subtitle, color = Muted, fontSize = 10.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun SimpleSection(title: String, description: String) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Night)
            .padding(24.dp),
        verticalArrangement = Arrangement.Center
    ) {
        Text("M64plus", color = Blue, fontSize = 12.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Spacer(Modifier.height(12.dp))
        Text(title, color = Color.White, fontSize = 28.sp, fontWeight = FontWeight.ExtraBold)
        Spacer(Modifier.height(8.dp))
        Text(description, color = Muted, fontSize = 14.sp, lineHeight = 21.sp)
    }
}
