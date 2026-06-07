.NET GC Integration sample
==========================

This is small example how you can use GC from .NET runtime in your applications. It's based on the [GC Sample](https://github.com/dotnet/runtime/tree/main/src/coreclr/gc/sample) from .NET runtime repository, and for now main value is build plumbing which allow you to build and use .NET GC outside of .NET runtime repository.

## How to build

Build assumes that you have [CMake](https://cmake.org/) installed on your system. Also you need to have [.NET Runtime](https://github.com/dotnet/runtime/) cloned in the `runtime` folder sitting next to the `gcsample` folder.

```
cmake -B build -S .
cmake --build builds
```

## How to run
```
.\build\Debug\gcsample.exe
```

You would see nothing except 'Done` message. But that mean that applicaton is working.
