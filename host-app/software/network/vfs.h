#ifndef VFS_H
#define VFS_H

#define VFS_IRWXU 1
#define VFS_IRWXG 2
#define VFS_IRWXO 4
#define VFS_ISDIR(x)   ( x & 1 ) // ((x) && (x) type == VFS_DIR) //! Macro to know if a given entry represents a directory 
#define VFS_ISREG(x)   ( x & 2 )

#ifdef __cplusplus
#define EXTERNC extern "C"
#else
#define EXTERNC
#endif
 
#include <stdint.h>

struct vfs;
struct vfs_file;
struct vfs_dir;
struct vfs_dirent;

typedef enum {
    e_vfs_files_only = 0,
    e_vfs_dirs_only,
    e_vfs_double_listed,
} into_mode_t;

struct vfs {
    void *path; // owned by file manager
    struct vfs_file *open_file; // reference only
};

struct vfs_file {
    void *file; // reference to File* class object from file manager
    struct vfs *parent_fs; // reference to whom we belong
    int eof;
};

struct vfs_dirent {
    void *file_info;
};

struct vfs_dir {
    void *entries;   // owned only
    int index;
    bool do_alternative;
    into_mode_t into_mode;
    bool cut;                 // the folder could not be read to its end: `entries` is what was read
    struct vfs_dirent *entry; // owned
    struct vfs *parent_fs;    // reference only
};

typedef struct vfs        vfs_t;       
typedef struct vfs_file   vfs_file_t;  
typedef struct vfs_dir    vfs_dir_t;   
typedef struct vfs_dirent vfs_dirent_t;

// Longest file name the VFS reports. Must be at least as large as INFO_SIZE
// in software/filemanager/filemanager.h, which is what the file system
// allocates for a long name: a smaller buffer here truncates the name in a
// directory listing, and the device then rejects DELE, SIZE and MDTM for the
// truncated name. Since every FTP client works from the listing, that would
// leave the file impossible to address at all.
#define VFS_NAME_MAX 128

typedef struct _vfs_stat_t {
    uint64_t st_size; // 64 bit: exFAT files of 4 GiB and more
    int st_mode;
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hr;
    uint8_t min;
    uint8_t sec;
    char name[VFS_NAME_MAX];
} vfs_stat_t;

EXTERNC void   vfs_load_plugin();
EXTERNC vfs_t *vfs_openfs();
EXTERNC void   vfs_closefs(vfs_t *);

EXTERNC vfs_file_t *vfs_open(vfs_t *fs, const char *name, const char *flags);
EXTERNC int vfs_close(vfs_file_t *file);       // T352 F4: 0, or -1 when the close lost data (a network drive)
EXTERNC int  vfs_read(void *buffer, int chunks, int chunk_len, vfs_file_t *file);
EXTERNC int  vfs_write(const void *buffer, int chunks, int chunk_len, vfs_file_t *file);
EXTERNC int  vfs_eof(vfs_file_t *file);
EXTERNC int  vfs_seek(vfs_file_t *file, uint64_t pos);     // 0, or -1
EXTERNC int  vfs_sync(vfs_file_t *file);                   // 0, or -1 when what was written did not reach the medium
EXTERNC uint64_t vfs_size(vfs_file_t *file);               // of the open file, with what was written to it
EXTERNC char *vfs_fullpath(vfs_t *fs, const char *name);   // the absolute path of name; the caller frees it
EXTERNC int  vfs_open_elsewhere(vfs_t *fs, const char *name);      // T367: 1 when the FileManager has this file open for writing
EXTERNC int  vfs_truncate(vfs_file_t *file);               // cuts the file at the current position; 0, or -1

EXTERNC vfs_dir_t *vfs_opendir(vfs_t *fs, const char *name, into_mode_t into_mode);
EXTERNC void vfs_closedir(vfs_dir_t *dir);
EXTERNC vfs_dirent_t *vfs_readdir(vfs_dir_t *dir);

EXTERNC int  vfs_stat_dirent(vfs_dirent_t *ent, vfs_stat_t *st);
EXTERNC int  vfs_stat(vfs_t *fs, const char *name, vfs_stat_t *st);
EXTERNC int  vfs_chdir(vfs_t *fs, const char *name);
EXTERNC char *vfs_getcwd(vfs_t *fs, void *args, int dummy);
EXTERNC int  vfs_rename(vfs_t *fs, const char *old_name, const char *new_name);
EXTERNC int  vfs_mkdir(vfs_t *fs, const char *name, int flags);
EXTERNC int  vfs_rmdir(vfs_t *fs, const char *name);
EXTERNC int  vfs_remove(vfs_t *fs, const char *name);

#endif
