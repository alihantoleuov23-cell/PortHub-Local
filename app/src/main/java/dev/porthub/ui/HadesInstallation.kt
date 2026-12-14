package dev.porthub.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import dev.porthub.JobState
import dev.porthub.ports.Recipe

internal val SetupPurple = Color(0xFFC199FF)

@Composable
internal fun HadesInstallation(
    recipe: Recipe, setup: JobState?, download: JobState?, build: JobState?,
    installed: Boolean, cached: Boolean, enabled: Boolean,
    onReinstall: () -> Unit, onUpdate: () -> Unit,
) {
    val busy = setup?.running == true
    val shape = RoundedCornerShape(18.dp)
    val subtle = MaterialTheme.colorScheme.onSurfaceVariant
    var expanded by rememberSaveable(recipe.id) { mutableStateOf(false) }
    Column(
        Modifier.fillMaxWidth().background(Color(0xEE18161F), shape)
            .border(1.dp, Color(0xFF41384F), shape).padding(18.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        if (busy) {
            val step = setup.setupStep
            val detail = when (step) {
                0 -> download
                1 -> build
                else -> null
            }?.takeIf { it.running }
            val stages = listOf("Steam game files", "Prepare Android app", "Install Hades", "Finish and launch")
            val fraction = detail?.progress?.takeIf { it > 0f }?.coerceAtMost(1f)
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Installing Hades", Modifier.weight(1f), style = MaterialTheme.typography.titleLarge)
                Text("Step ${step + 1} of ${stages.size}", color = SetupPurple, fontWeight = FontWeight.SemiBold)
            }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(detail?.message?.takeIf { it.isNotBlank() } ?: setup.message.ifBlank { setup.label },
                    Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
                if (fraction != null) Text("  ${(fraction * 100).toInt()}%", color = SetupPurple)
            }
            val bar = Modifier.fillMaxWidth().height(8.dp)
            val track = Color(0xFF3D354D)
            if (fraction == null) LinearProgressIndicator(bar, color = SetupPurple, trackColor = track)
            else LinearProgressIndicator(progress = { fraction }, modifier = bar, color = SetupPurple, trackColor = track)
            stages.forEachIndexed { index, stage ->
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (index < step) Icon(Icons.Filled.CheckCircle, "Complete", Modifier.size(24.dp), tint = SetupPurple)
                    else Box(Modifier.size(24.dp).border(1.dp, if (index == step) SetupPurple else subtle, CircleShape),
                        contentAlignment = Alignment.Center) {
                        if (index == step) Box(Modifier.size(12.dp).background(SetupPurple, CircleShape))
                    }
                    Text(stage, color = if (index == step) SetupPurple else if (index < step) Color.White else subtle,
                        fontWeight = if (index == step) FontWeight.Bold else FontWeight.Normal)
                }
            }
        } else {
            Text(if (installed) "Ready to play" else "Installation", style = MaterialTheme.typography.titleLarge)
            setup?.error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Text(when {
                installed && cached -> "Steam download saved on this device. Reinstall without downloading the game again."
                installed -> "Game files are stored in Hades. Your local saves stay on this device."
                cached -> "PortHub will check the saved download and build Hades on this device."
                else -> "PortHub downloads the Steam files, builds the Android app and imports your Steam Cloud saves. Allow about 8 GiB."
            }, style = MaterialTheme.typography.bodyMedium)
            if (!installed) Text("Android will ask you to confirm installation.", color = SetupPurple)
            if (installed || cached) {
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    if (installed && cached) OutlinedButton(onClick = onReinstall, enabled = enabled,
                        modifier = Modifier.focusRing(RoundedCornerShape(24.dp))) { Text("Reinstall") }
                    TextButton(onClick = onUpdate, enabled = enabled, modifier = Modifier.focusRing(RoundedCornerShape(24.dp))) {
                        Text(if (cached) "Update from Steam" else "Download again", color = SetupPurple)
                    }
                }
            }
            HorizontalDivider(color = Color(0xFF41384F))
            TextButton(onClick = { expanded = !expanded }, modifier = Modifier.focusRing(RoundedCornerShape(20.dp))) {
                Text("Compatibility and saves", color = SetupPurple)
                Icon(if (expanded) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore, null, tint = SetupPurple)
            }
            if (expanded) {
                Text(recipe.notes, style = MaterialTheme.typography.bodySmall, color = subtle)
                Text("Quit Hades before using the cloud menu. Exports and backups appear in Files → PortHub Saves. Steam Cloud is download-only.",
                    style = MaterialTheme.typography.bodySmall, color = subtle)
            }
        }
    }
}
