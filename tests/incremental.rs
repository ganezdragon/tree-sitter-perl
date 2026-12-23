use tree_sitter::{InputEdit, Parser, Point};

#[test]
fn resume_inside_external_tokens() {
    let mut parser = Parser::new();
    parser
        .set_language(&tree_sitter_perl::LANGUAGE.into())
        .unwrap();
    for source in [
        "print(<<A, <<B);\nfirst\nA\nsecond\nB\n1;\n",
        "$x =~ s/first/second/;\n",
    ] {
        let mut old = parser.parse(source, None).unwrap();
        assert!(!old.root_node().has_error(), "{}", source);
        let offset = source.find("second").unwrap() + 3;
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
        assert_eq!(
            incremental.root_node().to_sexp(),
            fresh.root_node().to_sexp(),
            "{edited}"
        );
    }
}
