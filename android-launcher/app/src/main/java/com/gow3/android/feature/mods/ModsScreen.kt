package com.gow3.android.feature.mods

import com.gow3.android.ui.NordicToggle as Toggle
import com.gow3.android.ui.NordicOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import com.gow3.android.R
import com.gow3.android.ui.components.LauncherColors

@Composable
internal fun GraphicsEffects(ini: Map<String, String>, save: (Map<String, String>) -> Unit) {
    val context = LocalContext.current
    val pt = context.resources.configuration.locales[0].language == "pt"
    fun tr(br: String, en: String) = if (pt) br else en
    val shadows = ini["gow2018_shadows"] ?: "sun"
    val fogOff = ini["gow2018_fog_off"] != "0"
    val low = ini["gow2018_low"] == "1"
    val noMirrors = ini["gow2018_no_mirrors"] == "1"
    val reflections = ini["gow2018_reflections"] ?: "auto"
    val ao = ini["gow2018_ao"] != "0"
    val dof = ini["gow2018_dof"] != "0"
    val ssr = ini["gow2018_ssr"] != "0"
    val colors = LauncherColors

    val res = ini["render_resolution"] ?: "720p"
    Text(tr("Geração de quadros · ZeroFG", "Frame generation · ZeroFG"), color = colors.gold,
        fontWeight = FontWeight.Bold)
    NordicOptions(listOf("1" to tr("Desligado", "Off"), "2" to "2×", "3" to "3×", "4" to "4×"),
        ini["gow2018_zerofg"] ?: "1") { save(mapOf("gow2018_zerofg" to it)) }
    Text(tr("O HUD mostra o total apresentado, até 120 FPS. O ZeroFG requer Vulkan 1.3 e pode aumentar a latência.",
        "The HUD includes generated frames, up to 120 FPS. ZeroFG requires Vulkan 1.3 and may increase latency."),
        color = colors.textMuted)
    Text(tr("Iluminação experimental · R259", "Experimental lighting · R259"),
        color = colors.gold, fontWeight = FontWeight.Bold)
    val precise = ini["gow259_precise"] == "1"
    val asyncFaults = ini["gow259_async"] == "1"
    val dma = ini["gow259_dma"] == "1"
    Toggle(tr("Leitura precisa da GPU", "Precise GPU readback"), precise) {
        save(mapOf("gow259_precise" to if (it) "1" else "0"))
    }
    Toggle(tr("Falhas de página assíncronas", "Asynchronous page faults"), asyncFaults) {
        save(mapOf("gow259_async" to if (it) "1" else "0"))
    }
    Toggle(tr("DMA dos shaders", "Shader DMA"), dma) {
        save(mapOf("gow259_dma" to if (it) "1" else "0"))
    }
    Text(when {
        precise && asyncFaults -> tr("Leitura precisa e assíncrona", "Precise, asynchronous readback")
        precise -> tr("Leitura precisa e síncrona", "Precise, synchronous readback")
        asyncFaults -> tr("Leitura relaxada e assíncrona", "Relaxed, asynchronous readback")
        else -> tr("Leitura seletiva original", "Original selective readback")
    }, color = colors.textPrimary)
    Text(tr("Reinicie o jogo após cada mudança. O DMA usa cache separado e pode reservar mais 520 MiB de RAM. Desligue as três opções para voltar ao padrão.",
        "Restart the game after each change. DMA uses a separate cache and may reserve another 520 MiB of RAM. Turn all three options off to restore defaults."),
        color = colors.textMuted)
    Text(tr("Qualidade dos modelos", "Model quality"), color = colors.gold, fontWeight = FontWeight.Bold)
    NordicOptions(listOf("0" to tr("Original", "Original"), "1" to tr("Média", "Medium"), "2" to tr("Baixa", "Low"), "3" to tr("Mínima", "Minimum")), (ini["gow2018_model_lod"] ?: "0")) {
        save(mapOf("gow2018_model_lod" to it))
    }
    Text(tr("Qualidade menor pode tornar a troca de modelos visível.",
        "Lower quality can make model transitions visible."), color = colors.textMuted)
    Text(tr("Reflexos e iluminação", "Reflections and lighting"), color = colors.gold, fontWeight = FontWeight.Bold)
    Toggle(tr("Espelhos", "Mirrors"), !noMirrors) {
        save(mapOf("gow2018_no_mirrors" to if (it) "0" else "1"))
    }
    if (noMirrors) Text(tr("Sem espelhos, o SSR também fica desligado.",
        "Turning off mirrors also disables SSR."), color = colors.textMuted)
    val internalHeight = when (res) {
        "480p", "854x480", "gsr720q", "fsr720q" -> 480
        "fsr720e" -> 424
        "native", "1080p", "1920x1080" -> 1080
        "720p", "1280x720", "gsr1080q", "fsr1080q" -> 720
        "540p", "960x540", "gsr720u", "gsr1080p", "fsr1080p" -> 540
        "360p", "640x360", "gsr720p", "fsr720p" -> 360
        else -> 0
    }
    if (internalHeight > 0) {
        Text(tr(if (noMirrors) "Refração" else "Reflexos e refração", if (noMirrors) "Refraction" else "Reflections and refraction"), color = colors.gold)
        val choices = listOf(540, 360, 288, 240, 180).filter { it < internalHeight }.map { "${it}p" }
        val selected = reflections.takeIf { it in choices } ?: "auto"
        val labels = mapOf("auto" to "Original", "540p" to tr("Muito alto","Very high"),
            "360p" to tr("Alto","High"), "288p" to tr("Médio","Medium"),
            "240p" to tr("Baixo","Low"), "180p" to tr("Mínimo","Minimum"))
        NordicOptions((listOf("auto") + choices).map { it to labels.getValue(it) }, selected) {
            save(mapOf("gow2018_reflections" to it))
        }
    }
    Toggle(tr("Oclusão de ambiente (SSAO)", "Ambient occlusion (SSAO)"), ao) {
        save(mapOf("gow2018_ao" to if (it) "1" else "0"))
    }
    if (ao && !noMirrors) Toggle(tr("Reflexos em espaço de tela (SSR)", "Screen-space reflections (SSR)"), ssr) {
        save(mapOf("gow2018_ssr" to if (it) "1" else "0"))
    }
    Toggle(tr("Profundidade de campo (DOF)", "Depth of field (DOF)"), dof) {
        save(mapOf("gow2018_dof" to if (it) "1" else "0"))
    }
    Text(tr("Sombras", "Shadows"), color = colors.gold)
    NordicOptions(listOf("all" to tr("Todas", "All"), "sun" to tr("Só sol", "Sun only"), "off" to tr("Sem", "Off")), shadows) {
        save(mapOf("gow2018_shadows" to it))
    }
    Toggle(tr("Névoa volumétrica", "Volumetric fog"), !fogOff) {
        save(mapOf("gow2018_fog_off" to if (it) "0" else "1"))
    }
    Toggle(stringResource(R.string.gow2018_low), low) { save(mapOf("gow2018_low" to if (it) "1" else "0")) }

}
