// Copyright (c) ZeroC, Inc.

module A
{
    struct Item { int x; }
}

module B
{
    struct Item { string s; }
    sequence<Item> Items;
    sequence<A::Item> OtherItems;

    interface Store
    {
        void put(Item item);
        void remove(string item);
    }

    enum Color { Red, Blue }
    const Color favorite = Red;
}

module C
{
    enum Color { Red, Green }
    const Color preferred = Red;
    const B::Color other = B::Blue;

    interface Converter { A::Item convert(B::Item item); }
}

module Outer
{
    interface Target { void outer(); }

    module Inner
    {
        interface Target;
        interface User { Target* get(); }
    }
}
