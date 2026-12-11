#ifndef GR_MTREE_H
#define GR_MTREE_H

/* The media tree: folders and the media in them, as the Media Browser shows them, without any UI.

   - Roots are the user's media folders and every drive; drives that come and go (USB disks, card
     readers, network drives) are followed with gr_mt_sync_drives().
   - A folder is read when it is first expanded, on a background job (FindFirstFileEx with the basic
     information level and large fetches), sorted there the way Explorer sorts (numbers by value) and
     handed to the window's thread in one piece: 40 000 files cost that job tens of milliseconds and the
     window's thread about two.
   - Real time: every folder read is watched from then on (ReadDirectoryChangesExW with the extended
     information, so a change carries the file's size, time and attributes and needs no look of its own).
     All watches share one completion port and one thread, so thousands of folders cost one thread.
     The job arms the watch before it reads, and changes that arrive while it reads are applied after, so
     nothing that happens in between is lost. A change is applied where it happened: an insertion in a
     sorted list of child indices (a 4-byte move per sibling), never a new reading of the folder. Only
     when the system's buffer overflows is the folder read again.
   - Node ids never change while the node exists: a selection survives every change and every reading.
     Nodes are 40-byte records in one array; names live in one pool, with a case-folded copy for search.
   - Regions read whole: the media folders, the folders the user adds, and (while a filter is on) any
     folder opened, are read with every subfolder, in the background, several folders at a time. A region
     has one watch over its whole subtree (a change names its path; it is applied in the folder it names),
     so thousands of folders cost one watch, not one each. Junctions and links are not followed; folders
     whose names start with a dot and node_modules are left for the user to open.
   - Nothing waits for the end: a big folder arrives in pieces (every few tens of milliseconds), each put
     in its sorted place as it comes, and every folder shows as soon as it is read.
   - A filter (types, extensions, a size range, a text) gives the flat list of rows a view shows, rebuilt
     only when something changed. Filtering, a folder shows only if something below it matches: each
     folder keeps how many files below it match, recomputed only along the path of what changed.
   - Changes are announced with the event returned by gr_mt_topic(). */

#include "base/gr_base.h"

typedef enum GrMtType {
    GR_MT_VIDEO, GR_MT_AUDIO, GR_MT_IMAGE, GR_MT_SUBTITLE, GR_MT_PROJECT, GR_MT_OTHER,
    GR_MT_FILE_TYPES,                       /* the file types filters choose among */
    GR_MT_FOLDER = GR_MT_FILE_TYPES, GR_MT_DRIVE, GR_MT_PLACE
} GrMtType;

enum {                                       /* GrMtNode.flags */
    GR_MT_DIR      = 1 << 0,
    GR_MT_EXPANDED = 1 << 1,
    GR_MT_LOADED   = 1 << 2,
    GR_MT_LOADING  = 1 << 3,
    GR_MT_ERROR    = 1 << 4,                 /* couldn't be read (access denied, gone) */
    GR_MT_HIDDEN   = 1 << 5,
    GR_MT_ROOT     = 1 << 6,
    GR_MT_DEAD     = 1 << 7,                 /* removed: the id may be given to a new node later */
    GR_MT_WATCHED  = 1 << 8,                 /* changes in it arrive as they happen */
    GR_MT_DEEP     = 1 << 9,                 /* in a region read whole (subfolders too) and watched as one */
    GR_MT_LINK     = 1 << 10,                /* a junction or symbolic link: never read on its own accord */
};

#define GR_MT_NONE UINT32_MAX

typedef struct GrMtNode {
    uint32_t parent;
    uint32_t dir;                            /* its children, once read (internal) */
    uint32_t name;                           /* offset in the name pool */
    uint16_t name_len;
    uint16_t ext;                            /* extension id, 0 = none */
    uint8_t  type;                           /* GrMtType */
    uint8_t  pad_;
    uint16_t flags;
    uint16_t error;                          /* the Windows error when GR_MT_ERROR */
    uint64_t size;
    int64_t  mtime;                          /* FILETIME */
} GrMtNode;

typedef struct GrMtRow { uint32_t node; uint16_t depth; } GrMtRow;

typedef struct GrMtFilter {
    uint32_t       types;                    /* bit per GrMtType; 0 = every type */
    const uint8_t* exts;                     /* one byte per extension id, non-zero = wanted; NULL = all */
    int            ext_count;
    uint64_t       size_min, size_max;       /* 0 and UINT64_MAX: no limit */
    const wchar_t* text;                     /* in the name, any case; NULL or empty: no text */
    bool           hidden;                   /* show hidden and system files */
} GrMtFilter;

typedef struct GrMtree GrMtree;

GrMtree*        gr_mt_create(void);
void            gr_mt_destroy(GrMtree* t);
uint32_t        gr_mt_topic(void);                    /* event: a = the tree */
void            gr_mt_add_places(GrMtree* t);         /* the user's media folders and the drives */
uint32_t        gr_mt_add_root(GrMtree* t, const wchar_t* path, const wchar_t* label, GrMtType type);
void            gr_mt_sync_drives(GrMtree* t);        /* drives that came or went */
void            gr_mt_remove_root(GrMtree* t, uint32_t node);
int             gr_mt_root_count(const GrMtree* t);
const wchar_t*  gr_mt_root_path(const GrMtree* t, int i, uint32_t* node, bool* is_drive);
void            gr_mt_expand(GrMtree* t, uint32_t node, bool open);
void            gr_mt_reload(GrMtree* t, uint32_t node);   /* read the folder again */
const GrMtNode* gr_mt_node(const GrMtree* t, uint32_t node);
const uint32_t* gr_mt_children(const GrMtree* t, uint32_t node, uint32_t* count);
const wchar_t*  gr_mt_name(const GrMtree* t, uint32_t node);   /* NUL-terminated */
int             gr_mt_path(const GrMtree* t, uint32_t node, wchar_t* out, int cap);

void            gr_mt_set_filter(GrMtree* t, const GrMtFilter* f);    /* copied */
const GrMtRow*  gr_mt_rows(GrMtree* t, uint32_t* count);              /* rebuilt here if needed */
uint32_t        gr_mt_version(const GrMtree* t);                      /* changes with the rows */
bool            gr_mt_filtering(const GrMtree* t);                    /* anything but folders is filtered */
/* Filtering: the files below a folder that match (-1: not known yet); *unread: its subfolders still to read */
int64_t         gr_mt_matches(const GrMtree* t, uint32_t node, uint32_t* unread);
int             gr_mt_searching(const GrMtree* t);                    /* folders waiting to be read whole */
bool            gr_mt_limited(const GrMtree* t);                      /* stopped reading whole at the item limit */

/* What is loaded, for filter controls */
int             gr_mt_ext_count(const GrMtree* t);                    /* ids 1 .. count-1 */
const wchar_t*  gr_mt_ext_name(const GrMtree* t, int ext);
GrMtType        gr_mt_ext_type(const GrMtree* t, int ext);
uint32_t        gr_mt_ext_files(const GrMtree* t, int ext);
uint32_t        gr_mt_type_files(const GrMtree* t, GrMtType type);
uint64_t        gr_mt_files(const GrMtree* t);                        /* files loaded */
uint32_t        gr_mt_shown_files(const GrMtree* t);                  /* files in the rows */
int             gr_mt_loading(const GrMtree* t);                      /* folders being read */
int             gr_mt_watching(const GrMtree* t);                     /* folders watched */
uint64_t        gr_mt_changes(const GrMtree* t);                      /* changes applied as they happened */
double          gr_mt_last_read_ms(const GrMtree* t, uint32_t* entries);   /* the last folder read */
const wchar_t*  gr_mt_type_name(GrMtType type);
GrMtType        gr_mt_file_type(const wchar_t* path);      /* by its extension alone */

#endif
