//! The draft accepts unfinished text. Convert to typed SDK values only
//! when validating, counting or saving. Row identity survives sibling edits.
use ::musikcore::predicates::*;
use chrono::{DateTime, Local, NaiveDate, NaiveDateTime};

pub type Schema = TrackPredicateQuerySchema;
const DATE: &str = "%Y-%m-%d %H:%M:%S";

#[derive(Debug)]
pub struct Rule {
    pub id: usize,
    pub negations: usize,
    pub node: Node,
}

#[cfg(test)]
mod tests {
    use super::*;
    use ::musikcore::Sort;

    fn schema() -> Schema {
        Schema {
            fields: vec![Field {
                key: "last_played".into(),
                kind: FieldType::Timestamp,
            }],
            custom_tag_type: FieldType::Text,
            tests: vec![
                Test {
                    kind: FieldType::Timestamp,
                    comparison: Comparison::Before,
                    operand: Operand::UtcSeconds,
                    minimum: 0,
                    maximum: i64::MAX,
                },
                Test {
                    kind: FieldType::Timestamp,
                    comparison: Comparison::OlderThanDays,
                    operand: Operand::Days,
                    minimum: 1,
                    maximum: 36500,
                },
                Test {
                    kind: FieldType::Text,
                    comparison: Comparison::Contains,
                    operand: Operand::Text,
                    minimum: 0,
                    maximum: 0,
                },
            ],
            orders: vec![Sort::Album],
        }
    }

    #[test]
    fn saved_tags_and_exact_dates_survive_round_trip() {
        let schema = schema();
        let original = Predicate::Any(vec![
            Predicate::Not(Box::new(Predicate::Not(Box::new(Predicate::Test {
                field: "tag:CaseSensitive".into(),
                comparison: Comparison::Contains,
                value: Value::Text("Été".into()),
            })))),
            Predicate::Test {
                field: "last_played".into(),
                comparison: Comparison::Before,
                value: Value::Number(1729931402),
            },
        ]);
        let mut next = 0;
        let draft = Rule::load(&original, &schema, &mut next);
        assert_eq!(draft.build(&schema).unwrap(), original);
        assert!(parse_time("2024-02-29 12:01").is_some());
        assert!(parse_time("2023-02-29").is_none());
    }

    #[test]
    fn incomplete_and_out_of_range_rules_point_to_the_same_row() {
        let schema = schema();
        let mut next = 0;
        let mut rule = Rule::blank(&schema, &mut next);
        let id = rule.id;
        for value in ["", "0", "-1", "36501", "3.5", "90"] {
            let Node::Condition(leaf) = &mut rule.node else {
                unreachable!()
            };
            leaf.op = Comparison::OlderThanDays;
            leaf.input = value.into();
            if value == "90" {
                assert!(rule.build(&schema).is_ok());
            } else {
                assert_eq!(rule.build(&schema).unwrap_err().0, id);
            }
        }
        let empty = Rule::new(
            &mut next,
            Node::Group {
                any: false,
                children: vec![],
            },
        );
        let empty_id = empty.id;
        rule.append(empty, &mut next);
        assert_eq!(rule.build(&schema).unwrap_err().0, empty_id);
    }
}

#[derive(Debug)]
pub enum Node {
    Group {
        any: bool,
        children: Vec<Rule>,
    },
    Condition(Condition),
    Everything,
}

#[derive(Debug)]
pub struct Condition {
    pub field: String,
    pub op: Comparison,
    pub input: String,
    // Preserve an exact timestamp across DST overlaps if left untouched.
    pub timestamp: Option<i64>,
}

fn local_time(seconds: i64) -> String {
    DateTime::from_timestamp(seconds, 0)
        .map(|date| date.with_timezone(&Local).format(DATE).to_string())
        .unwrap_or_default()
}

fn parse_time(text: &str) -> Option<i64> {
    let date = NaiveDateTime::parse_from_str(text, DATE)
        .or_else(|_| NaiveDateTime::parse_from_str(text, "%Y-%m-%d %H:%M"))
        .or_else(|_| {
            NaiveDate::parse_from_str(text, "%Y-%m-%d").map(|day| day.and_time(Default::default()))
        })
        .ok()?;
    date.and_local_timezone(Local).single().map(|time| time.timestamp())
}

impl Condition {
    pub fn blank(schema: &Schema, key: &str) -> Self {
        let op = schema
            .tests_for(key)
            .min_by_key(|test| test.comparison != Comparison::Contains)
            .map_or(Comparison::Equal, |test| test.comparison);
        Self {
            field: key.to_owned(),
            op,
            input: String::new(),
            timestamp: None,
        }
    }

    pub fn test<'a>(&self, schema: &'a Schema) -> Option<&'a Test> {
        schema.tests_for(&self.field).find(|t| t.comparison == self.op)
    }

    pub fn operand(&self, schema: &Schema) -> Option<Operand> {
        self.test(schema).map(|t| t.operand)
    }

    fn build(&self, schema: &Schema) -> Result<Predicate, String> {
        let test = self
            .test(schema)
            .ok_or("This comparison is unavailable. Change the field or refresh.")?;
        let value = match test.operand {
            Operand::None => Value::None,
            Operand::Text => {
                if self.input.is_empty() {
                    return Err("Enter a value for the marked rule.".into());
                }
                Value::Text(self.input.clone())
            }
            kind => {
                let n = if kind == Operand::UtcSeconds {
                    self.timestamp
                        .filter(|&t| local_time(t) == self.input)
                        .or_else(|| parse_time(self.input.trim()))
                        .ok_or("Enter an unambiguous local date and time (YYYY-MM-DD HH:MM:SS).")?
                } else {
                    self.input
                        .trim()
                        .parse()
                        .map_err(|_| "Enter a whole number for the marked rule.")?
                };
                if !(test.minimum..=test.maximum).contains(&n) {
                    return Err(format!(
                        "Enter a value between {} and {}.",
                        test.minimum, test.maximum
                    ));
                }
                Value::Number(n)
            }
        };
        Ok(Predicate::Test {
            field: self.field.clone(),
            comparison: self.op,
            value,
        })
    }
}

pub type Validation = (usize, String);

impl Rule {
    pub fn new(next: &mut usize, node: Node) -> Self {
        *next += 1;
        Self {
            id: *next,
            negations: 0,
            node,
        }
    }

    pub fn blank(schema: &Schema, next: &mut usize) -> Self {
        Self::new(next, Node::Condition(Condition::blank(schema, &schema.fields[0].key)))
    }

    pub fn load(mut predicate: &Predicate, schema: &Schema, next: &mut usize) -> Self {
        let mut negations = 0;
        while let Predicate::Not(child) = predicate {
            negations += 1;
            predicate = child;
        }
        let node = match predicate {
            Predicate::MatchAll => Node::Everything,
            Predicate::All(children) | Predicate::Any(children) => Node::Group {
                any: matches!(predicate, Predicate::Any(_)),
                children: children.iter().map(|p| Self::load(p, schema, next)).collect(),
            },
            Predicate::Test {
                field,
                comparison,
                value,
            } => {
                let mut condition = Condition {
                    field: field.clone(),
                    op: *comparison,
                    input: String::new(),
                    timestamp: None,
                };
                condition.input = match value {
                    Value::None => String::new(),
                    Value::Text(text) => text.clone(),
                    Value::Number(n) if condition.operand(schema) == Some(Operand::UtcSeconds) => {
                        condition.timestamp = Some(*n);
                        local_time(*n)
                    }
                    Value::Number(n) => n.to_string(),
                };
                Node::Condition(condition)
            }
            Predicate::Not(_) => unreachable!(),
        };
        let mut rule = Self::new(next, node);
        rule.negations = negations;
        rule
    }

    pub fn build(&self, schema: &Schema) -> Result<Predicate, Validation> {
        let mut predicate = match &self.node {
            Node::Everything => Predicate::MatchAll,
            Node::Condition(leaf) => leaf.build(schema).map_err(|error| (self.id, error))?,
            Node::Group {
                children,
                any,
            } => {
                if children.is_empty() {
                    return Err((self.id, "Fill or remove the empty group.".into()));
                }
                let rules =
                    children.iter().map(|c| c.build(schema)).collect::<Result<Vec<_>, _>>()?;
                if *any {
                    Predicate::Any(rules)
                } else {
                    Predicate::All(rules)
                }
            }
        };
        for _ in 0..self.negations {
            predicate = Predicate::Not(Box::new(predicate));
        }
        Ok(predicate)
    }

    pub fn unrestricted(&self) -> bool {
        matches!(self.node, Node::Everything) && self.negations == 0
    }

    pub fn append(&mut self, child: Rule, next: &mut usize) {
        if let Node::Group {
            children,
            ..
        } = &mut self.node
        {
            children.push(child);
        } else {
            // Standalone comparisons created via the SDK gain an outer group
            // only if the user actually adds a sibling.
            let group = Self::new(
                next,
                Node::Group {
                    any: false,
                    children: vec![],
                },
            );
            let old = std::mem::replace(self, group);
            if !old.unrestricted() {
                self.append(old, next);
            }
            self.append(child, next);
        }
    }
}
