// T327 S7 (UX review 2026-12-18): the fixed reasons (FhResult::why, FhHealth::not_compactable) the F8 page prints after "Not compacted: " / "Nothing freed: ". One line of 480p each:
// the render bench measures every one through fh_page_whys. Header only, so that the bench reads the same strings without linking flashhealth.cc.
#ifndef HOST_FLASHHEALTH_WHYS_H
#define HOST_FLASHHEALTH_WHYS_H
// The reasons the F8 page can show after "Not compacted: " / "Nothing freed: " (one line of 480p; the render bench measures every one through fh_page_whys).
#define FHW_NO_MEMORY "no memory"
#define FHW_TOO_MANY_FILES_FOR_THE_CHECK "too many files for the check to list"
#define FHW_A_FOLDER_IS_NESTED_TOO_DEEP_ "a folder is nested too deep for the check"
#define FHW_A_FILE_NAME_OR_PATH_IS_TOO_L "a file name or path is too long to rewrite"
#define FHW_A_FILE_IS_READ_ONLY_IT_CANNO "a file is read-only: it cannot be rewritten"
#define FHW_A_FILE_NAME_HAS_A_CHARACTER_ "a file name has a character that cannot be kept"
#define FHW_THE_FILE_SYSTEM_HAS_ERRORS_B "the file system has errors (broken chains)"
#define FHW_STOPPED "stopped"
#define FHW_THE_BACKUP_COULD_NOT_BE_WRIT "the backup could not be written"
#define FHW_A_FOLDER_CANNOT_BE_MADE_AGAI "a folder cannot be made again"
#define FHW_NO_FREE_RUN_FOR_A_FILE_WHILE "no free run for a file while writing it back"
#define FHW_A_FILE_CANNOT_BE_MADE_AGAIN "a file cannot be made again"
#define FHW_A_FILE_CANNOT_BE_WRITTEN_BAC "a file cannot be written back"
#define FHW_THE_BACKUP_ENDS_BEFORE_ITS_L "the backup ends before its last record"
#define FHW_NO_BACKUP_OF_A_CUT_REWRITE_O "no backup of a cut rewrite of this flash drive"
#define FHW_THE_BACKUP_CANNOT_BE_READ "the backup cannot be read"
#define FHW_A_FOLDER_IS_TOO_DEEP_NO_CLUS "a folder is too deep: no cluster is called lost"
#define FHW_A_LOST_CHAIN_COULD_NOT_BE_FR "a lost chain could not be freed"
#define FHW_A_REWRITE_WAS_CUT_WRITE_ITS_ "a rewrite was cut: write its files back first"
#define FHW_THE_BACKUP_PLACE_IS_TOO_SMAL "the backup place is too small"
#define FHW_THE_BACKUP_DID_NOT_READ_BACK "the backup did not read back: nothing changed"
#define FHW_THE_BACKUP_PLACE_CANNOT_TAKE "the backup place cannot take the record"
#define FHW_THE_DRIVE_CANNOT_TAKE_THE_MA "the drive cannot take the marker"
#define FHW_THE_DRIVE_COULD_NOT_BE_EMPTI "the drive could not be emptied"
#define FHW_MARKER "the marker stays: only Format clears it"
#define FHW_BAK_DEL "the backup could not be deleted"
#define FHW_BAK_DEL2 "the backup stays: delete flashdrive.bak.pnd"   // the record beside the backup on the medium (FTP or the File Browser); Format does not touch the medium
#define FHW_WRITER_FMT "%s has a file open: try again later"
// T327 review 2, finding 1: a torn FAT sector (an erase and a cut) makes every file behind it end early and its tail look lost. Freeing those "lost" clusters or rewriting the drive
// would give the data away: nothing is written but a cut rewrite's restore (it rewrites every file from its backup).
#define DAMAGED_TEXT "FAT damaged. Format or restore a backup"
#define DIR_DAMAGED_TEXT "Directory damaged. Format or restore a backup"   // a torn directory (h.torn): erased entries, not a FAT that ends early          // the page puts it after "Not compacted: " / "Nothing freed: " in one line of 480p

static inline int fh_page_whys(const char *const **list)
{
    static const char *const w[] = { FHW_NO_MEMORY, FHW_TOO_MANY_FILES_FOR_THE_CHECK, FHW_A_FOLDER_IS_NESTED_TOO_DEEP_, FHW_A_FILE_NAME_OR_PATH_IS_TOO_L, FHW_A_FILE_IS_READ_ONLY_IT_CANNO, FHW_A_FILE_NAME_HAS_A_CHARACTER_, FHW_THE_FILE_SYSTEM_HAS_ERRORS_B, FHW_STOPPED, FHW_THE_BACKUP_COULD_NOT_BE_WRIT, FHW_A_FOLDER_CANNOT_BE_MADE_AGAI, FHW_NO_FREE_RUN_FOR_A_FILE_WHILE, FHW_A_FILE_CANNOT_BE_MADE_AGAIN, FHW_A_FILE_CANNOT_BE_WRITTEN_BAC, FHW_THE_BACKUP_ENDS_BEFORE_ITS_L, FHW_NO_BACKUP_OF_A_CUT_REWRITE_O, FHW_THE_BACKUP_CANNOT_BE_READ, FHW_A_FOLDER_IS_TOO_DEEP_NO_CLUS, FHW_A_LOST_CHAIN_COULD_NOT_BE_FR, FHW_A_REWRITE_WAS_CUT_WRITE_ITS_, FHW_THE_BACKUP_PLACE_IS_TOO_SMAL, FHW_THE_BACKUP_DID_NOT_READ_BACK, FHW_THE_BACKUP_PLACE_CANNOT_TAKE, FHW_THE_DRIVE_CANNOT_TAKE_THE_MA, FHW_THE_DRIVE_COULD_NOT_BE_EMPTI, FHW_MARKER, FHW_BAK_DEL, FHW_BAK_DEL2, DAMAGED_TEXT, DIR_DAMAGED_TEXT };
    *list = w;
    return (int)(sizeof(w) / sizeof(w[0]));
}

#endif
