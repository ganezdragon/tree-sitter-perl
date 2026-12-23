use tree_sitter::{InputEdit, Parser, Point};

#[test]
fn edit_second_heredoc() {
    check_edit("print(<<A, <<B);\nfirst\nA\nsecond\nB\n1;\n", "sec");
}

#[test]
fn edit_substitution_replacement() {
    // The runtime may reparse the whole substitution. test/scanner.c forces separator replay.
    check_edit("$y =~ s{a}{b}g;\n$z = 2;\n", "b");
}

fn check_edit(source: &str, before_edit: &str) {
    let mut parser = Parser::new();
    parser
        .set_language(&tree_sitter_perl::LANGUAGE.into())
        .unwrap();
    let mut old = parser.parse(source, None).unwrap();
    assert!(!old.root_node().has_error(), "{}", source);
    let offset = source.find(before_edit).unwrap() + before_edit.len();
    let prefix = &source[..offset];
    let point = Point::new(
        prefix.matches('\n').count(),
        prefix.rsplit('\n').next().unwrap().len(),
    );
    old.edit(&InputEdit {
        start_byte: offset,
        old_end_byte: offset,
        new_end_byte: offset + 1,
        start_position: point,
        old_end_position: point,
        new_end_position: Point::new(point.row, point.column + 1),
    });
    let mut edited = source.to_owned();
    edited.insert(offset, 'x');
    let incremental = parser.parse(&edited, Some(&old)).unwrap();
    let fresh = parser.parse(&edited, None).unwrap();
    assert!(!fresh.root_node().has_error());
    compare(incremental.root_node(), fresh.root_node());
}

fn compare(actual: tree_sitter::Node, expected: tree_sitter::Node) {
    assert_eq!(actual.kind(), expected.kind());
    assert_eq!(actual.range(), expected.range());
    assert_eq!(actual.is_missing(), expected.is_missing());
    assert_eq!(actual.child_count(), expected.child_count());
    for i in 0..actual.child_count() as u32 {
        compare(actual.child(i).unwrap(), expected.child(i).unwrap());
    }
}
