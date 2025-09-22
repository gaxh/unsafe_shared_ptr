#ifndef __UNSAFE_SHARED_PTR_H__
#define __UNSAFE_SHARED_PTR_H__

#include <functional>
#include <utility>

#include <assert.h>

namespace private_api {

enum class ControlType : unsigned {
    WithCDeleter,
    WithClosureDeleter,
    WithSSO,
};

template<typename Element>
struct Control {
    unsigned strong_ref;
    unsigned weak_ref;
    ControlType type;
    Element *pointer;

    Control(ControlType type, Element *pointer):
        strong_ref(1), weak_ref(0), type(type), pointer(pointer) {}
};

template<typename Element>
using CDeleterFunction = void (*)(Element *);

template<typename Element>
using ClosureDeleterFunction = std::function<void(Element *)>;

template<typename Element>
struct ControlWithCDeleter : Control<Element>{
    CDeleterFunction<Element> c_deleter;

    ControlWithCDeleter(ControlType type, Element *pointer, CDeleterFunction<Element> c_deleter):
        Control<Element>(type, pointer), c_deleter(c_deleter) {}
};

template<typename Element>
struct ControlWithClosureDeleter : Control<Element> {
    ClosureDeleterFunction<Element> closure_deleter;

    ControlWithClosureDeleter(ControlType type, Element *pointer, ClosureDeleterFunction<Element> closure_deleter) :
        Control<Element>(type, pointer), closure_deleter(std::move(closure_deleter)) {}
};

template<typename Element>
struct ControlWithSSO : ControlWithCDeleter<Element> {
    alignas(alignof(Element)) char storage[sizeof(Element)];

    ControlWithSSO(ControlType type, Element *pointer, CDeleterFunction<Element> c_deleter):
        ControlWithCDeleter<Element>(type, pointer, c_deleter) {}
};

template<typename Element, typename Deleter, 
    typename std::enable_if< std::is_convertible<Deleter, CDeleterFunction<Element>>::value, int >::type = 0>
Control<Element> *CreateControlWithCustomDeleter(Element *p, Deleter &&d) {
    ControlWithCDeleter<Element> *c = new ControlWithCDeleter<Element> (
        ControlType::WithCDeleter, p, std::move(d)
    );
    return c;
}

template<typename Element, typename Deleter, 
    typename std::enable_if< !std::is_convertible<Deleter, CDeleterFunction<Element>>::value, int >::type = 0>
Control<Element> *CreateControlWithCustomDeleter(Element *p, Deleter &&d) {
    ControlWithClosureDeleter<Element> *c = new ControlWithClosureDeleter<Element> (
        ControlType::WithClosureDeleter, p, std::move(d)
    );
    return c;
}

template<typename Element>
void DefaultDeleteFunc(Element *p) {
    delete p;
}

template<typename Element>
void DefaultDestructFunc(Element *p) {
    p->~Element();
}

template<typename Element, typename ... ConstructArgs>
Control<Element> *CreateControlWithSSO(ConstructArgs && ... args) {
    ControlWithSSO<Element> *c = new ControlWithSSO<Element> (
        ControlType::WithSSO, 0, DefaultDestructFunc<Element>
    );
    c->pointer = (Element *)c->storage;
    new (c->pointer) Element( std::forward<ConstructArgs>(args) ... );
    return c;
}

template<typename Element>
void ControlDeleteElement(Control<Element> *c) {
    switch(c->type) {
        case ControlType::WithCDeleter:
            ((ControlWithCDeleter<Element> *)c)->c_deleter(c->pointer);
            break;
        case ControlType::WithClosureDeleter:
            ((ControlWithClosureDeleter<Element> *)c)->closure_deleter(c->pointer);
            break;
        case ControlType::WithSSO:
            ((ControlWithSSO<Element> *)c)->c_deleter(c->pointer);
            break;
    }
    c->pointer = 0;
}

template<typename Element>
void ControlDestroy(Control<Element> *c) {
    switch(c->type) {
        case ControlType::WithCDeleter:
            delete (ControlWithCDeleter<Element> *)c;
            break;
        case ControlType::WithClosureDeleter:
            delete (ControlWithClosureDeleter<Element> *)c;
            break;
        case ControlType::WithSSO:
            delete (ControlWithSSO<Element> *)c;
            break;
    }
}

} // namespace private_api {

template<typename Element>
class UnsafeSharedPtr {
public:
    UnsafeSharedPtr() {}

    UnsafeSharedPtr(Element *p) {
        if(p) {
            m_control = private_api::CreateControlWithCustomDeleter(
                    p, private_api::DefaultDeleteFunc<Element>);
        }
    }

    template<typename Deleter>
    UnsafeSharedPtr(Element *p, Deleter d) {
        if(p) {
            m_control = private_api::CreateControlWithCustomDeleter(
                    p, std::move(d));
        }
    }

    ~UnsafeSharedPtr() {
        Reset();
    }

    UnsafeSharedPtr(const UnsafeSharedPtr &rhs) {
        if(rhs.m_control) {
            rhs.m_control->strong_ref++;
            m_control = rhs.m_control;
        }
    }

    UnsafeSharedPtr(UnsafeSharedPtr &&rhs) {
        Swap(rhs);
    }

    UnsafeSharedPtr &operator=(const UnsafeSharedPtr &rhs) {
        if(this == &rhs) {
            return *this;
        }

        Reset();

        if(rhs.m_control) {
            rhs.m_control->strong_ref++;
            m_control = rhs.m_control;
        }
        return *this;
    }

    UnsafeSharedPtr &operator=(UnsafeSharedPtr &&rhs) {
        if(this == &rhs) {
            return *this;
        }

        Reset();

        Swap(rhs);
        return *this;
    }

    void Swap(UnsafeSharedPtr &rhs) {
        std::swap(m_control, rhs.m_control);
    }

    void Reset() {
        if(!m_control) {
            return;
        }

        unsigned old_strong_ref = m_control->strong_ref--;
        unsigned old_weak_ref = m_control->weak_ref;

        if(old_strong_ref == 1) {
            // new strong ref is 0
            // we should free or destruct element
            private_api::ControlDeleteElement<Element>(m_control);

            if(old_weak_ref == 0) {
                // weak ref is 0
                // we should delete control
                private_api::ControlDestroy<Element>(m_control);
            }
        }
        m_control = 0;
    }

    Element *Get() const {
        return m_control ? m_control->pointer : 0;
    }

    Element &operator* () const {
        assert(m_control);
        return *m_control->pointer;
    }

    Element *operator-> () const {
        assert(m_control);
        return m_control->pointer;
    }

    unsigned StrongRef() const {
        return m_control ? m_control->strong_ref : 0;
    }

    unsigned WeakRef() const {
        return m_control ? m_control->weak_ref : 0;
    }

    template<typename ... ConstructArgs>
    static UnsafeSharedPtr Make(ConstructArgs && ... args) {
        private_api::Control<Element> *c = private_api::CreateControlWithSSO<Element>( std::forward<ConstructArgs>(args) ... );
        return UnsafeSharedPtr {c};
    }

private:
    UnsafeSharedPtr(private_api::Control<Element> *c) : m_control(c) {}

private:
    template<typename U>
    friend class UnsafeWeakPtr;

    private_api::Control<Element> *m_control = 0;
};

template<typename Element>
class UnsafeWeakPtr {
public:
    UnsafeWeakPtr() {}

    ~UnsafeWeakPtr() {
        Reset();
    }

    UnsafeWeakPtr(const UnsafeWeakPtr &rhs) {
        if(rhs.m_control) {
            rhs.m_control->weak_ref++;
            m_control = rhs.m_control;
        }
    }

    UnsafeWeakPtr(UnsafeWeakPtr &&rhs) {
        Swap(rhs);
    }

    UnsafeWeakPtr &operator=(const UnsafeWeakPtr &rhs) {
        if(this == &rhs) {
            return *this;
        }

        Reset();

        if(rhs.m_control) {
            rhs.m_control->weak_ref++;
            m_control = rhs.m_control;
        }
        return *this;
    }

    UnsafeWeakPtr &operator=(UnsafeWeakPtr &&rhs) {
        if(this == &rhs) {
            return *this;
        }

        Reset();

        Swap(rhs);
        return *this;
    }

    UnsafeWeakPtr(const UnsafeSharedPtr<Element> &rhs) {
        if(rhs.m_control) {
            rhs.m_control->weak_ref++;
            m_control = rhs.m_control;
        }
    }

    UnsafeWeakPtr &operator=(const UnsafeSharedPtr<Element> &rhs) {
        Reset();

        if(rhs.m_control) {
            rhs.m_control->weak_ref++;
            m_control = rhs.m_control;
        }

        return *this;
    }

    void Reset() {
        if(!m_control) {
            return;
        }

        unsigned old_strong_ref = m_control->strong_ref;
        unsigned old_weak_ref = m_control->weak_ref--;

        if(old_strong_ref == 0 && old_weak_ref == 1) {
            // element has been destructed/deleted here (strong ref == 0)
            // ONLY destroy Control instance
            private_api::ControlDestroy<Element>(m_control);
        }
        m_control = 0;
    }

    void Swap(UnsafeWeakPtr &rhs) {
        std::swap(m_control, rhs.m_control);
    }

    UnsafeSharedPtr<Element> Lock() const {
        if(!m_control) {
            return UnsafeSharedPtr<Element>{};
        }

        unsigned old_strong_ref = m_control->strong_ref;

        if(old_strong_ref == 0) {
            return UnsafeSharedPtr<Element>{};
        }

        m_control->strong_ref++;

        return UnsafeSharedPtr<Element>{m_control};
    }

    unsigned StrongRef() const {
        return m_control ? m_control->strong_ref : 0;
    }

    unsigned WeakRef() const {
        return m_control ? m_control->weak_ref : 0;
    }

private:
    private_api::Control<Element> *m_control = 0;
};


#endif

