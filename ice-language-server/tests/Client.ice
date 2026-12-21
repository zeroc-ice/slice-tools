// Copyright (c) ZeroC, Inc.

module App
{
    interface Registry;

    interface Client
    {
        Registry* registry();
    }
}
