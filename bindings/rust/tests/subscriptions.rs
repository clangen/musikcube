use musikcore::EventSource;
use std::{
    cell::{Cell, RefCell},
    rc::Rc,
};

#[test]
fn subscriptions_deliver_in_order_and_can_outlive_source() {
    /* source destruction retires callbacks without invalidating independent
    subscription owners; dropping a subscription stops future deliveries. */
    let source = EventSource::<usize>::new().unwrap();
    let calls = Rc::new(RefCell::new(Vec::new()));
    let first = calls.clone();
    let a = source.subscribe(move |value| first.borrow_mut().push((*value, 1))).unwrap();
    let second = calls.clone();
    let b = source.subscribe(move |value| second.borrow_mut().push((*value, 2))).unwrap();
    source.publish(&10).unwrap();
    assert_eq!(*calls.borrow(), [(10, 1), (10, 2)]);
    drop(a);
    source.publish(&20).unwrap();
    assert_eq!(*calls.borrow(), [(10, 1), (10, 2), (20, 2)]);
    drop(source);
    drop(b);
}

#[test]
fn callback_can_remove_itself_without_freeing_its_current_invocation() {
    /* native unsubscribe skips its wait inside delivery. the trampoline must
    independently keep the Rust closure alive through the remaining callback. */
    let source = EventSource::<()>::new().unwrap();
    let subscription = Rc::new(RefCell::new(None));
    let own = subscription.clone();
    let calls = Rc::new(Cell::new(0));
    let out = calls.clone();
    *subscription.borrow_mut() = Some(
        source
            .subscribe(move |_| {
                own.borrow_mut().take();
                out.set(out.get() + 1);
            })
            .unwrap(),
    );
    source.publish(&()).unwrap();
    source.publish(&()).unwrap();
    assert_eq!(calls.get(), 1);
}

#[test]
fn callback_panics_unwind_after_native_delivery_and_source_remains_usable() {
    /* panic containment must preserve the C delivery scope and allow later
    subscribers to run rather than leaking a native in-delivery marker. */
    let source = EventSource::<()>::new().unwrap();
    let panic = source.subscribe(|_| panic!("subscriber panic")).unwrap();
    let calls = Rc::new(Cell::new(0));
    let out = calls.clone();
    let _normal = source.subscribe(move |_| out.set(out.get() + 1)).unwrap();
    assert!(
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| source.publish(&()).unwrap()))
            .is_err()
    );
    assert_eq!(calls.get(), 1);
    drop(panic);
    source.publish(&()).unwrap();
    assert_eq!(calls.get(), 2);
}
