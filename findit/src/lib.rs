pub mod cache;
pub mod format;
pub mod indexer;
pub mod mft;
pub mod model;
pub mod query;
pub mod search;
pub mod server;

pub use cache::{
    default_cache_path, load_cache, roots_match, save_cache, CacheError, CACHE_MAGIC, CACHE_VERSION,
};
pub use format::{format_size, format_timestamp_local, format_timestamp_utc};
pub use indexer::{
    build_index, discover_fixed_drives, normalize_root, ExcludeRules, IndexOptions,
    DEFAULT_EXCLUDES,
};
pub use mft::{drive_letter_from_root, try_index_ntfs_volume, MftError};
pub use model::{
    DirNode, FileEntry, FileIndex, IndexMethod, IndexProgress, IndexStats, SortField, SortOrder,
    ROOT_PARENT,
};
pub use query::{parse_query, parse_query_at, wildcard_match, Query, QueryExpr};
pub use search::{score_entry, search, SearchHit, SearchOptions, SearchResults};
pub use server::{
    format_results_json, json_escape, parse_json, run_server, run_server_with_options, JsonValue,
    ServerOptions,
};
pub mod duplicates;
