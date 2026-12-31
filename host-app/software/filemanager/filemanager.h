#ifndef FILEMANAGER_H
#define FILEMANAGER_H

#include <stdint.h>

#include "path.h"
#include "file_system.h"
#include "filesystem_root.h"
#include "cached_tree_node.h"
#include "observer.h"
#include "embedded_fs.h"

#ifdef OS
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
typedef TaskHandle_t FmTaskId;
#elif defined(FM_HOSTED_LOCK)
// T352 D2: the tests of the lock run the real FileManager on a hosted system with threads
#include <pthread.h>
typedef pthread_t FmTaskId;
#else
//typedef void * SemaphoreHandle_t;
#endif

#define INFO_SIZE 128

class MountPoint
{
    Path *path;
    File *file;
	FileSystemInFile *emb;
	uint32_t last_used;   // for LRU eviction; larger is more recent
public:
	MountPoint(SubPath *p, File *f, FileSystemInFile *e) {
		path = p->get_new_path();
	    file = f;
		emb = e;
		last_used = 0;
	}

	void touch(uint32_t seq) { last_used = seq; }
	uint32_t get_last_used(void) { return last_used; }

	~MountPoint() {
	    delete path;
	    delete emb;
	}

	File *get_file() {
		return file;
	}

	FileSystemInFile *get_embedded() {
		return emb;
	}

	const char *get_path() {
	    return path->get_path();
	}

	bool match(FileSystem *fs, SubPath *sp) {
		return (file->get_file_system() == fs) && (sp->match(path));
	}
};

typedef enum  {
	eRefreshDirectory,  // Contents of directory have changed
	eNodeAdded,			// New Node
	eNodeRemoved,       // Node no longer exists (deleted)
	eNodeMediaRemoved,  // Node lost all its children
	eNodeUpdated,		// Node status changed (= redraw line)
	eChangeDirectory,   // Request to change current directory within observer task
} eFileManagerEventType;

class FileManagerEvent
{
public:
    eFileManagerEventType eventType;
	mstring pathName;
	mstring newName;

	FileManagerEvent(eFileManagerEventType e, const char *p, const char *n = "") : eventType(e), pathName(p), newName(n) {  }
	~FileManagerEvent() { }
};

struct ManagedTempEntry
{
	mstring path;
	uint32_t open_count;
	bool delete_on_last_close;
};


#define FM_PRIVATE_MAX  4           // private files at once (T358 review F4: the settings block has three secrets)
#define FM_PRIVATE_PATH 160         // the longest path of one, with its end: the settings block's SETLOC_PATH_MAX

class FileManager
{
#ifdef OS
    SemaphoreHandle_t serializer;
    FmTaskId owner;         // the task that holds the serializer, 0 when none (T352 D2)
    int depth;              // how often it holds it
#elif defined(FM_HOSTED_LOCK)
    pthread_mutex_t serializer;
    FmTaskId owner;
    int depth;
    bool has_owner;
#endif
	IndexedList<MountPoint *>mount_points;
    IndexedList<File *>open_file_list;
	IndexedList<ManagedTempEntry *>managed_temp_entries;
	uint32_t next_temp_seq;
	bool temp_auto_cleanup_enabled;
	bool temp_use_cache_subfolder_enabled;
	//IndexedList<Path *>used_paths;
	IndexedList<ObserverQueue *>observers;
	CachedTreeNode *root;
	FileSystem *rootfs;

    FileManager() : mount_points(8, NULL), open_file_list(16, NULL), managed_temp_entries(16, NULL), next_temp_seq(0), mount_use_seq(0), temp_auto_cleanup_enabled(true), temp_use_cache_subfolder_enabled(true), /*used_paths(8, NULL), */observers(4, NULL) {
        for (int i = 0; i < FM_PRIVATE_MAX; i++) {
            private_files[i][0] = 0;
        }
        root = new CachedTreeNode(NULL, "RootNode");
        root->get_file_info()->attrib = AM_DIR;
        rootfs = new FileSystem_Root(root);
#ifdef OS
        serializer = xSemaphoreCreateRecursiveMutex();
        owner = 0;
        depth = 0;
#elif defined(FM_HOSTED_LOCK)
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&serializer, &a);
        owner = 0;
        depth = 0;
        has_owner = false;
#endif
    }

    ~FileManager() {
#ifdef OS
    	vSemaphoreDelete(serializer);
#endif
        for(int i=0;i<mount_points.get_elements();i++) {
            release_mount_point(mount_points[i]);
        }

        for(int i=0;i<open_file_list.get_elements();i++) {
        	delete open_file_list[i];
        }
		for(int i=0;i<managed_temp_entries.get_elements();i++) {
		    delete managed_temp_entries[i];
		}
/*
        for(int i=0;i<used_paths.get_elements();i++) {
        	delete used_paths[i];
        }
*/
        delete rootfs;
        delete root;
    }

	FRESULT find_pathentry(PathInfo &pathInfo, bool enter_mount);
	FRESULT fopen_impl(PathInfo &pathInfo, uint8_t flags, File **, bool priv = false, bool sole = false);
    // T358 finding 3: the folders one task holds (hold_paths): nobody else writes, renames, deletes or makes anything at or below them
    enum { FM_HELD_MAX = 18 };
    char held_paths[FM_HELD_MAX][FM_PRIVATE_PATH];
    int  held_n = 0;
    void *held_by = 0;
    static void *this_task() {
#ifdef OS
        return (void *)xTaskGetCurrentTaskHandle();
#elif defined(FM_HOSTED_LOCK)
        return (void *)pthread_self();
#else
        return 0;
#endif
    }
    bool is_held(PathInfo &pathInfo, bool above = false);   // above: a folder that holds one of them counts, too (a rename or delete of it)
    bool is_written(PathInfo &pathInfo);                    // T367: a file with exactly this path is open for writing (the lock is held)
    // T352 D3, T358 review F4: the files only the host's own code may open (the network drives' passwords, the TLS sessions): the paths as given, none cut (set_private_file / add_private_file refuse a path that does not fit)
    char private_files[FM_PRIVATE_MAX][FM_PRIVATE_PATH];
    bool (*private_rule)(const char *p, size_t n) = 0;      // beside the list: a rule over the path (set_private_rule)
    bool is_private(PathInfo &pi);
    bool is_private_name(const char *p, size_t n);          // p: a path with no slash at its end, n its length
    bool (*guard_rule)(const char *p, size_t n) = 0;        // T360 D17: files everybody reads and only the host's own code changes (set_guard_rule)
    bool is_guarded(PathInfo &pi);
    static size_t bare(PathInfo &pi, mstring &work, const char **p);      // the path of a walk with no slash at its end, from its elements: a walk puts the names of the medium there, not in the path's own text
	FRESULT rename_impl(PathInfo &from, PathInfo &to, bool priv = false);
    bool own_inside(PathInfo &from, PathInfo &to);          // the folder `from` holds a file that is private or guarded there, or would be at `to`
	FRESULT delete_file_impl(PathInfo &pathInfo, bool priv = false);
	void release_mount_point(MountPoint *mp);
	void discard_mounts_of_file(const char *path);
	void get_temp_directory_path(const char *category, mstring &directory_out);
	FRESULT build_temp_path(const char *category, const char *suggested_name, uint32_t seq, bool unique_name, uint32_t suffix,
	        bool create_dirs, mstring &canonical_path_out);
	ManagedTempEntry *find_managed_temp_entry(const char *path);
	bool is_path_under_managed_root(const char *path);
	void note_managed_temp_open(File *file);
	void note_managed_temp_deleted(const char *path);
	void note_managed_temp_renamed(const char *old_path, const char *new_path);
	void enforce_temp_limits(void);

//	friend class FileDirEntry;

    void lock() {
#ifdef OS
    	xSemaphoreTakeRecursive(serializer, portMAX_DELAY);
        owner = xTaskGetCurrentTaskHandle();
        depth++;
#elif defined(FM_HOSTED_LOCK)
        pthread_mutex_lock(&serializer);
        owner = pthread_self();
        has_owner = true;
        depth++;
#endif
    }
    void unlock() {
#ifdef OS
        if (--depth == 0) {
            owner = 0;
        }
    	xSemaphoreGiveRecursive(serializer);
#elif defined(FM_HOSTED_LOCK)
        if (--depth == 0) {
            has_owner = false;
        }
        pthread_mutex_unlock(&serializer);
#endif
    }

    // T352 D2: the serializer is not held while a REMOTE drive (a network share) answers. A remote call takes the lock off for its time and
    // puts it back (RemoteWindow below). Only the task that holds the lock can do that, and only for a FileSystem that says is_remote(): the
    // path of every other drive is the old one, byte for byte.
    int release_all() {
#ifdef OS
        if (owner != xTaskGetCurrentTaskHandle() || depth == 0) {
            return 0;
        }
        int d = depth;
        depth = 0;
        owner = 0;
        for (int i = 0; i < d; i++) {
            xSemaphoreGiveRecursive(serializer);
        }
        return d;
#elif defined(FM_HOSTED_LOCK)
        if (!has_owner || !pthread_equal(owner, pthread_self()) || depth == 0) {
            return 0;
        }
        int d = depth;
        depth = 0;
        has_owner = false;
        for (int i = 0; i < d; i++) {
            pthread_mutex_unlock(&serializer);
        }
        return d;
#else
        return 0;
#endif
    }
    void reacquire(int d) {
        for (int i = 0; i < d; i++) {
            lock();
        }
    }
    class RemoteWindow {
        FileManager *fm;
        FileSystem *fs;
        int levels;
    public:
        RemoteWindow(FileManager *m, FileSystem *f) : fm(m), fs(0), levels(0) {
            if (f && f->is_remote()) {
                fs = f;
                fs->acquire();                  // the drive stays until the window is closed, whatever happens to its root entry
                levels = fm->release_all();
            }
        }
        ~RemoteWindow() {
            if (fs) {
                fm->reacquire(levels);
                fs->release();
            }
        }
    };
    friend class RemoteWindow;
    FRESULT fclose_impl(File *f, bool window);
    class FsHold {
        FileSystem *fs;
    public:
        explicit FsHold(FileSystem *f) : fs(f && f->is_remote() ? f : 0) { if (fs) { fs->acquire(); } }
        ~FsHold() { if (fs) { fs->release(); } }
    };
public:
    // T404: the lock for a caller that must not wait without an end (the USB task); false = not granted
    bool try_lock(int ticks) {
#ifdef OS
        if (!xSemaphoreTakeRecursive(serializer, ticks)) {
            return false;
        }
        owner = xTaskGetCurrentTaskHandle();
        depth++;
#elif defined(FM_HOSTED_LOCK)
        if (pthread_mutex_trylock(&serializer)) {
            return false;
        }
        owner = pthread_self();
        has_owner = true;
        depth++;
#endif
        return true;
    }
    void end_try_lock(void) { unlock(); }


    static FileManager* getFileManager() {
#ifndef _NO_FILE_ACCESS
		static FileManager file_manager;
		return &file_manager;
#else
		return 0;
#endif
	}

    static const char *eventStrings[];

    void dump(void) {
		lock();
		printf("** This is a dump of the state of the file manager **\n");
		root->dump(0);

    	printf("\nOpen files %d:\n", open_file_list.get_elements());

    	for(int i=0;i<open_file_list.get_elements();i++) {
    		File *f = open_file_list[i];
    		char szbuf[21];
    		printf("'%s' (%s), FS=%p\n", f->get_path(), u64_dec(f->get_size(), szbuf), f->get_file_system());
    	}

    	printf("\nMount Points:\n");
    	for(int i=0;i<mount_points.get_elements();i++) {
    		MountPoint *f = mount_points[i];
    		printf("%p: %s\n", f->get_embedded(), f->get_path());
    	}
		unlock();
	}

	void invalidate(CachedTreeNode *obj);
	void remove_from_parent(CachedTreeNode *o);
    void add_root_entry(CachedTreeNode *obj);
    void remove_root_entry(CachedTreeNode *obj);

    MountPoint *add_mount_point(SubPath *path, File *, FileSystemInFile *);
    MountPoint *find_mount_point(SubPath *path, FileInfo *info);

    // Mount points are a cache: entering the same image twice costs nothing.
    // Without a bound it is also a leak, because nothing releases them until
    // the media goes away, so browsing a collection of images accumulates one
    // open file each. Bounded here, least recently used first.
    uint32_t mount_use_seq;
    bool is_mount_evictable(MountPoint *mp);
    void evict_mount_points(void);

    // Functions to use / handle path objects:
    Path *get_new_path(const char *owner) {
    	Path *p = new Path();
    	p->owner = owner;
    	//used_paths.append(p);
    	return p;
    }
    void  release_path(Path *p) {
    	//used_paths.remove(p);
    	delete p;
    }

    bool  is_path_valid(const char *p, FileInfo *inf = NULL);
    bool  is_path_valid(Path *p);
    bool  is_path_writable(Path *p);

    void  get_display_string(Path *p, const char *filename, char *buffer, int width);

    FRESULT get_free(Path *path, uint32_t &free, uint32_t &cluster_size);
    FRESULT fs_read_sector(Path *path, uint8_t *buffer, int track, int sector);
    FRESULT fs_write_sector(Path *path, uint8_t *buffer, int track, int sector);
    FRESULT fs_allocate_sector(Path *path, int track, int sector, bool alloc);

    FRESULT fstat(Path *path, const char *filename, FileInfo &info);
    FRESULT fstat(const char *path, const char *name, FileInfo &info);
    FRESULT fstat(const char *pathname, FileInfo &info);

    // T352 D3, T358 review F4: files that no caller of the ordinary calls can open, list, stat, rename or delete (FTP, the web server, REST, the file browser's copy and the bug report all
    // come through them): the host's own code opens them with fopen_private, asks fstat_private and removes with delete_private. add_private_file / set_private_file: false when the path is longer than
    // FM_PRIVATE_PATH - 1 or the list is full; nothing is cut and nothing is added then (a name cut short would protect another file than the secret). set_private_file replaces the list by one path.
    bool set_private_file(const char *path);
    bool add_private_file(const char *path);
    // A path (n characters, no slash at its end) for which the rule says true is private as well, wherever it lies: for files whose place is not known at the time (T358: the secrets of a
    // settings folder on a card that is not, or not certainly, this board's). Kept when the list is cleared; null: no rule.
    void set_private_rule(bool (*rule)(const char *p, size_t n)) { private_rule = rule; }
    // T360 D17: a file for which this rule says true is listed and read by everybody; to write, delete or rename it the ordinary calls answer FR_DENIED (the board's access key). The host's own
    // code writes it with fopen_private and removes it with delete_private, as a private one: is_own_path is true for both kinds.
    void set_guard_rule(bool (*rule)(const char *p, size_t n)) { guard_rule = rule; }
    bool is_own_path(const char *path);
    bool is_private_path(const char *path);
    FRESULT fopen_private(const char *path, uint8_t flags, File **);
    FRESULT fstat_private(const char *path, FileInfo &info);
    FRESULT delete_private(const char *path);
    FRESULT rename_private(const char *old_name, const char *new_name);
    FRESULT fopen(Path *path, const char *filename, uint8_t flags, File **);
    FRESULT fopen(const char *path, const char *filename, uint8_t flags, File **);
	FRESULT fopen(const char *pathname, uint8_t flags, File **);

	FRESULT get_temp_path(const char *category, const char *suggested_name, mstring *canonical_path_out);
	FRESULT ensure_temp_directory(const char *category, mstring &directory_out);
	FRESULT create_temp_file(const char *category, const char *suggested_name, uint8_t open_flags, File **file, mstring *canonical_path_out);
	FRESULT save_temp_file(const char *category, const char *suggested_name, const uint8_t *data, uint32_t len, mstring *canonical_path_out);

	void set_temp_auto_cleanup_enabled(bool enabled) { temp_auto_cleanup_enabled = enabled; }
	void set_temp_use_cache_subfolder_enabled(bool enabled) { temp_use_cache_subfolder_enabled = enabled; }
	bool is_temp_auto_cleanup_enabled(void) { return temp_auto_cleanup_enabled; }
	bool is_temp_use_cache_subfolder_enabled(void) { return temp_use_cache_subfolder_enabled; }

    FRESULT fclose(File *f);      // T352 F4: the result of the close (a network drive's last block); a caller that writes must look at it
    // MultiCore T327: the files under `prefix` that are open for writing (an FTP upload into the flash drive); the flash drive's repairs wait for none
    int     count_open_writes(const char *prefix);
    // T358: from now on only the calling task writes, renames, deletes or makes something at or below these folders; every other task (FTP, REST, the web page) is refused with FR_LOCKED.
    // n 0: no folder is held any more. False (and nothing is held): a path that does not fit.
    bool    hold_paths(const char *const *paths, int n);
    // T367: one writer per file, for the FTP server. is_open_for_writing: exactly this path, whoever opened it, or a path another task holds (hold_paths). fopen_sole: FR_LOCKED when it is, asked and opened under one lock.
    bool    is_open_for_writing(Path *path, const char *filename);
    FRESULT fopen_sole(Path *path, const char *filename, uint8_t flags, File **);
    bool    is_open_for_writing(const char *pathname);
    FRESULT fopen_sole(const char *pathname, uint8_t flags, File **);
    FRESULT fcopy(const char *path, const char *filename, const char *dest, const char *dest_filename, bool overwrite);

    // T360: a file that is open for writing is neither renamed nor deleted: FR_LOCKED, asked under the lock. A caller closes its own file first.
    FRESULT rename(Path *old_path, const char *old_name, Path *new_path, const char *new_name);
    FRESULT rename(Path *path, const char *old_name, const char *new_name);
    FRESULT rename(const char *old_name, const char *new_name);

    FRESULT delete_file(Path *path, const char *name);
    FRESULT delete_file(const char *pathname);
    FRESULT delete_recursive(Path *path, const char *name);

    FRESULT create_dir(Path *path, const char *name);
    FRESULT create_dir(const char *pathname);

	FRESULT open_directory(const char *path, Directory **dir, FileInfo *info = NULL);
    // Any answer but FR_OK: the folder could not be read to its end. `target` then holds what was read before, and the caller owns those entries as it does the others.
    FRESULT get_directory(Path *p, IndexedList<FileInfo *> &target, const char *matchPattern);
    // T360: every visible entry of a folder once, with the filters of get_directory (hidden, private) and nothing kept: a folder of any size in constant memory. The visitor runs under the folder's hold.
    // FR_OK only when the folder was read to its end.
    // T393: `all` = the hidden and the private ones too ("." and ".." never): for a walk that copies, moves, deletes or counts a folder's content; never for a list somebody reads.
    FRESULT walk_directory(Path *p, void (*visit)(void *ctx, FileInfo &info), void *ctx, bool all = false);
    FRESULT print_directory(const char *path);
    FRESULT load_file(const char *path, const char *filename, uint8_t *mem, uint32_t maxlen, uint32_t *transferred);
    FRESULT save_file(bool overwrite, const char *path, const char *filename, const uint8_t *mem, uint32_t len, uint32_t *transferred);

    void registerObserver(ObserverQueue *q) {
    	observers.append(q);
    }
    void deregisterObserver(ObserverQueue *q) {
    	observers.remove(q);
        // Unsubscribed observers will never consume their pending events.
        FileManagerEvent *event;
        while ((event = (FileManagerEvent *)q->waitForEvent(0))) {
            delete event;
        }
    }
    void sendEventToObservers(eFileManagerEventType e, const char *p, const char *n="") {
        // printf("Sending FM event to %d observers: %d %s %s\n", observers.get_elements(), e, p, n);
    	for(int i=0;i<observers.get_elements();i++) {
    		ObserverQueue *q = observers[i];
    		if (!q) {
    		    continue;
    		}
    		FileManagerEvent *ev = new FileManagerEvent(e, p, n);
    		// printf("[%d]", FileManagerEvent :: numFME);
    		if (!(q->putEvent(ev))) {
                // printf("Failed to post message to queue #%d - %s.\n", i, q->getName());
                delete ev;
    		} else {
    		    // printf("Sent FM event at %p to %s. (%s)\n", ev, q->getName(), p);
    		}
    	}
    }
};

#endif
