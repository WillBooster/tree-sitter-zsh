//! Zsh grammar for the [WillBooster Tree-sitter runtime](https://crates.io/crates/willbooster-tree-sitter).
//!
//! ```
//! let mut parser = tree_sitter::Parser::new();
//! parser.set_language(&tree_sitter_zsh::LANGUAGE.into()).unwrap();
//! let tree = parser.parse("print -r -- \"${(q)file}\" **/*.log(.om[1,5])\n").unwrap();
//! assert!(!tree.root_node().has_error());
//! ```

use tree_sitter_language::LanguageFn;

unsafe extern "C" {
    fn tree_sitter_zsh() -> *const ();
}

/// The Zsh language compiled from the bundled parser and external scanner.
pub const LANGUAGE: LanguageFn = unsafe { LanguageFn::from_raw(tree_sitter_zsh) };

/// JSON descriptions of the node types this grammar produces.
pub const NODE_TYPES: &str = include_str!("../../src/node-types.json");
