use super::rules::*;
use crate::{appearance::palette, widgets::TextEditExt};
use ::musikcore::{Sort, predicates::*};
use eframe::egui::{self, RichText, Ui};

pub fn order_name(order: Sort) -> &'static str {
    match order {
        Sort::Album => "Album",
        Sort::Title => "Title",
        Sort::Artist => "Artist",
        Sort::DateAddedAscending => "First added",
        Sort::DateAddedDescending => "Recently added",
        Sort::DateUpdatedAscending => "First updated",
        Sort::DateUpdatedDescending => "Recently updated",
        Sort::LastPlayedAscending => "Least recently played",
        Sort::LastPlayedDescending => "Recently played",
        Sort::RatingAscending => "Lowest rated",
        Sort::RatingDescending => "Highest rated",
        Sort::PlayCountAscending => "Least played",
        Sort::PlayCountDescending => "Most played",
        Sort::Genre => "Genre",
        Sort::Duration => "Duration",
    }
}

fn operation(op: Comparison) -> &'static str {
    match op {
        Comparison::Equal => "is",
        Comparison::Contains => "contains",
        Comparison::StartsWith => "starts with",
        Comparison::Missing => "is missing",
        Comparison::Less => "is less than",
        Comparison::AtMost => "is at most",
        Comparison::Greater => "is greater than",
        Comparison::AtLeast => "is at least",
        Comparison::Before => "is before",
        Comparison::OnOrAfter => "is on or after",
        Comparison::InLastDays => "is in the last",
        Comparison::OlderThanDays => "is older than",
    }
}

fn label(key: &str) -> String {
    if key.starts_with("tag:") {
        return key.to_owned();
    }
    let mut name = key.replace('_', " ");
    if let Some(first) = name.get_mut(..1) {
        first.make_ascii_uppercase();
    }
    name
}

fn rating(stars: i64) -> String {
    if stars == 0 {
        "Unrated".into()
    } else if stars == 1 {
        "1 star".into()
    } else {
        format!("{stars} stars")
    }
}

fn condition(ui: &mut Ui, leaf: &mut Condition, schema: &Schema, width: f32) -> bool {
    let colors = palette(ui.ctx());
    let mut changed = false;
    // Anchor the operator and value columns. Nested levels only indent the field.
    let op_width = 145.0;
    let field_width = (width - op_width - 220.0).max(100.0);
    egui::ComboBox::from_id_salt("field")
        .width(field_width)
        .truncate()
        .selected_text(label(&leaf.field))
        .show_ui(ui, |ui| {
            for field in &schema.fields {
                if ui.selectable_label(field.key == leaf.field, label(&field.key)).clicked()
                    && field.key != leaf.field
                {
                    *leaf = Condition::blank(schema, &field.key);
                    changed = true;
                }
            }
        });
    let old = leaf.operand(schema);
    egui::ComboBox::from_id_salt("comparison")
        .width(op_width)
        .truncate()
        .selected_text(operation(leaf.op))
        .show_ui(ui, |ui| {
            for test in schema.tests_for(&leaf.field) {
                if ui
                    .selectable_value(&mut leaf.op, test.comparison, operation(test.comparison))
                    .changed()
                {
                    if old != Some(test.operand) || test.operand == Operand::None {
                        leaf.input.clear();
                        leaf.timestamp = None;
                    }
                    changed = true;
                }
            }
        });
    let input_width = width - field_width - op_width - 2.0 * ui.spacing().item_spacing.x;
    match leaf.operand(schema) {
        None | Some(Operand::None) => {
            ui.allocate_space(egui::vec2(input_width, 1.0));
        }
        Some(Operand::Rating) => {
            let selected = leaf.input.parse::<i64>().ok().filter(|n| (0..=5).contains(n));
            egui::ComboBox::from_id_salt("rating")
                .width(input_width)
                .selected_text(selected.map_or("Choose rating".into(), rating))
                .show_ui(ui, |ui| {
                    let test = leaf.test(schema).unwrap();
                    for n in test.minimum.max(0)..=test.maximum.min(5) {
                        changed |= ui
                            .selectable_value(&mut leaf.input, n.to_string(), rating(n))
                            .changed();
                    }
                });
        }
        Some(kind) => {
            let unit = match kind {
                Operand::Days => "days",
                Operand::Seconds => "seconds",
                _ => "",
            };
            let width = if unit.is_empty() {
                input_width
            } else {
                input_width - 64.0
            };
            let mut value = egui::TextEdit::singleline(&mut leaf.input).desired_width(width - 10.0);
            if kind == Operand::UtcSeconds {
                value = value.hint_text("YYYY-MM-DD HH:MM:SS");
            }
            let response = ui.add(value.select_on_tab());
            changed |= response.changed();
            if kind == Operand::UtcSeconds {
                response.on_hover_text("Local time. A date alone means midnight.");
            }
            if !unit.is_empty() {
                ui.add_sized(
                    [58.0, 20.0],
                    egui::Label::new(RichText::new(unit).color(colors.muted)),
                );
            }
        }
    }
    changed
}

// Defer structural edits until the row traversal finishes. Numeric IDs stay
// with their rule when an earlier sibling is removed or the view scrolls.
enum Action {
    Add(usize, bool),
    Remove(usize),
}

#[derive(Default)]
pub struct Rows {
    pub next: usize,
    pub invalid: Option<usize>,
    reveal: Option<usize>,
    action: Option<Action>,
    changed: bool,
}

fn locate(rule: &mut Rule, id: usize) -> Option<&mut Rule> {
    if rule.id == id {
        return Some(rule);
    }
    if let Node::Group {
        children,
        ..
    } = &mut rule.node
    {
        return children.iter_mut().find_map(|r| locate(r, id));
    }
    None
}

impl Rows {
    fn buttons(&mut self, ui: &mut Ui, group: usize) {
        if ui.button("+ Rule").clicked() {
            self.action = Some(Action::Add(group, false));
        }
        if ui.button("+ Group").clicked() {
            self.action = Some(Action::Add(group, true));
        }
    }

    fn row(&mut self, ui: &mut Ui, rule: &mut Rule, depth: usize, schema: &Schema) {
        let colors = palette(ui.ctx());
        let id = rule.id;
        let response = ui
            .push_id(id, |ui| {
                ui.horizontal(|ui| {
                    let indent = depth.min(5) as f32 * 14.0;
                    ui.add_space(indent);
                    let mut inverted = rule.negations % 2 == 1;
                    if ui.checkbox(&mut inverted, "Not").changed() {
                        rule.negations = usize::from(inverted);
                        self.changed = true;
                    }
                    // Reserve the same action column for every row.
                    let width = ui.available_width() - 76.0;
                    ui.allocate_ui_with_layout(
                        egui::vec2(width, 26.0),
                        egui::Layout::left_to_right(egui::Align::Center),
                        |ui| {
                            ui.set_min_width(width);
                            match &mut rule.node {
                                Node::Group {
                                    any,
                                    ..
                                } => {
                                    egui::ComboBox::from_id_salt("match")
                                        .width(154.0)
                                        .selected_text(if *any {
                                            "Match any rule"
                                        } else {
                                            "Match all rules"
                                        })
                                        .show_ui(ui, |ui| {
                                            self.changed |= ui
                                                .selectable_value(any, false, "Match all rules")
                                                .changed();
                                            self.changed |= ui
                                                .selectable_value(any, true, "Match any rule")
                                                .changed();
                                        });
                                    self.buttons(ui, id);
                                }
                                Node::Condition(leaf) => {
                                    self.changed |= condition(ui, leaf, schema, width)
                                }
                                Node::Everything => {
                                    ui.label("All tracks");
                                }
                            }
                        },
                    );
                    if depth > 0 && ui.button("Remove").clicked() {
                        self.action = Some(Action::Remove(id));
                    }
                })
            })
            .response;
        if self.invalid == Some(id) {
            ui.painter().rect_stroke(
                response.rect.expand(1.0),
                3,
                egui::Stroke::new(1.0, colors.red),
                egui::StrokeKind::Outside,
            );
        }
        if self.reveal == Some(id) {
            response.scroll_to_me(None);
            self.reveal = None;
        }
        if depth > 0
            && let Node::Group {
                children,
                ..
            } = &mut rule.node
        {
            for child in children {
                self.row(ui, child, depth + 1, schema);
            }
        }
    }

    pub fn show(&mut self, ui: &mut Ui, root: &mut Rule, schema: &Schema, height: f32) -> bool {
        self.changed = false;
        if matches!(root.node, Node::Group { .. }) {
            self.row(ui, root, 0, schema);
        } else {
            ui.horizontal(|ui| {
                ui.label(if root.unrestricted() {
                    "No rules · all tracks"
                } else {
                    "Rules"
                });
                self.buttons(ui, root.id);
            });
        }
        egui::ScrollArea::vertical()
            .id_salt("rules")
            .max_height(height)
            .auto_shrink([false, true])
            .show(ui, |ui| {
                ui.set_min_height(28.0);
                if let Node::Group {
                    children,
                    ..
                } = &mut root.node
                {
                    for child in children {
                        self.row(ui, child, 1, schema);
                    }
                } else if !root.unrestricted() {
                    self.row(ui, root, 1, schema);
                }
            });
        match self.action.take() {
            None => return self.changed,
            Some(Action::Add(id, group)) => {
                let mut child = Rule::blank(schema, &mut self.next);
                self.reveal = Some(child.id);
                if group {
                    child = Rule::new(
                        &mut self.next,
                        Node::Group {
                            any: false,
                            children: vec![child],
                        },
                    );
                }
                if let Some(parent) = locate(root, id) {
                    parent.append(child, &mut self.next);
                }
            }
            Some(Action::Remove(id)) => {
                fn remove(rule: &mut Rule, id: usize) {
                    if let Node::Group {
                        children,
                        ..
                    } = &mut rule.node
                    {
                        children.retain(|c| c.id != id);
                        for child in children {
                            remove(child, id);
                        }
                    }
                }
                remove(root, id);
                if root.id == id
                    || matches!(&root.node,Node::Group{children,..} if children.is_empty())
                {
                    *root = Rule::new(&mut self.next, Node::Everything);
                }
            }
        }
        true
    }
}
