package dev.porthub.ports

import android.database.MatrixCursor
import android.os.CancellationSignal
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract.Document
import android.provider.DocumentsContract.Root
import android.provider.DocumentsProvider
import java.io.File
import java.io.FileNotFoundException

/** Read-only snapshots visible in Android Files without shared storage permissions. */
class HadesDocuments : DocumentsProvider() {
    companion object {
        const val ROOT = "hades-saves"
        private val columns = arrayOf(Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS)
        private val rootColumns = arrayOf(Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_TITLE,
            Root.COLUMN_FLAGS, Root.COLUMN_MIME_TYPES, Root.COLUMN_ICON)
        private val snapshot = Regex("""(Export|Backup)_[0-9_-]+_Profile[1-4]\.sav""")
        fun valid(file: File) = snapshot.matches(file.name) && file.isFile && file.length() > 0 &&
            file.canonicalFile == file.absoluteFile
    }

    private val dir get() = File(requireNotNull(context).filesDir.canonicalFile, ROOT)
    override fun onCreate() = true

    override fun queryRoots(projection: Array<out String>?) =
        MatrixCursor(projection ?: rootColumns).apply {
            newRow().add(Root.COLUMN_ROOT_ID, ROOT).add(Root.COLUMN_DOCUMENT_ID, ROOT)
                .add(Root.COLUMN_TITLE, "PortHub Saves").add(Root.COLUMN_FLAGS, Root.FLAG_LOCAL_ONLY)
                .add(Root.COLUMN_ICON, requireNotNull(context).applicationInfo.icon)
                .add(Root.COLUMN_MIME_TYPES, "application/octet-stream")
        }

    private fun resolve(id: String): File {
        if (!snapshot.matches(id)) throw FileNotFoundException()
        return File(dir, id).takeIf(::valid) ?: throw FileNotFoundException()
    }

    private fun MatrixCursor.entry(file: File?) {
        newRow().add(Document.COLUMN_DOCUMENT_ID, file?.name ?: ROOT)
            .add(Document.COLUMN_DISPLAY_NAME, file?.name ?: "Hades")
            .add(Document.COLUMN_MIME_TYPE, if (file == null) Document.MIME_TYPE_DIR else "application/octet-stream")
            .add(Document.COLUMN_SIZE, file?.length()).add(Document.COLUMN_LAST_MODIFIED, file?.lastModified())
            .add(Document.COLUMN_FLAGS, 0)
    }

    override fun queryDocument(documentId: String, projection: Array<out String>?) =
        MatrixCursor(projection ?: columns).apply { entry(if (documentId == ROOT) null else resolve(documentId)) }

    override fun queryChildDocuments(parentDocumentId: String, projection: Array<out String>?, sortOrder: String?) =
        MatrixCursor(projection ?: columns).apply {
            if (parentDocumentId != ROOT) throw FileNotFoundException()
            dir.listFiles()?.filter(::valid)?.sortedByDescending { it.lastModified() }?.forEach { entry(it) }
        }

    override fun openDocument(documentId: String, mode: String, signal: CancellationSignal?): ParcelFileDescriptor {
        if (mode != "r") throw FileNotFoundException("Read only")
        return ParcelFileDescriptor.open(resolve(documentId), ParcelFileDescriptor.MODE_READ_ONLY)
    }
}
