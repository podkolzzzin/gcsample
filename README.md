.NET GC Integration sample
==========================

> GitHub mirror of the [original repository on Codeberg](https://codeberg.org/kant2002/gcsample), created by [@kant2002](https://github.com/kant2002).

This is small example how you can use GC from .NET runtime in your applications. It's based on the [GC Sample](https://github.com/dotnet/runtime/tree/main/src/coreclr/gc/sample) from .NET runtime repository, and for now main value is build plumbing which allow you to build and use .NET GC outside of .NET runtime repository.

## How to build

Build assumes that you have [CMake](https://cmake.org/) installed on your system. Also you need to have [.NET Runtime](https://github.com/dotnet/runtime/) cloned in the `runtime` folder sitting next to the `gcsample` folder.

```
cmake -B build -S .
cmake --build build
```

## How to run
```
.\build\minimal\Debug\minimal.exe
.\build\with_config\Debug\with_config.exe
```

You would see nothing except 'Done` message. But that mean that applicaton is working.

## How it works

The sample provides three super minimal things which is required to use GC from .NET runtime in your applications.
- Interface between GC and EE (your environment). This is class GCToEEInterface.
- Thread store for storing list of Threads managed by GC. This is class ThreadStore.
- Managed thread abstraction. This is class Thread.

Current minimal EE is really really simple. 
- It does not support creation of new managed threads, 
- it does not support proving configuration for the GC, 
- it does not support finalization of managed objects
- it does not support diagnostic inspecting of the EE
- it does not support scan roots
- it does not support producing ETW events from GC
- it does not support proper locking, so not really multi-threaded
- it does not support Linux and Mac.
The only thing it does support is 
- getting and enumeration of allocation contexts
- managing preemptive GC

Data types defined in the environment.

```csharp
class My
{
    public My m_pOther1;
    public int dummy_inbetween;
    public My m_pOther2;
}
```

The code which is run with GC usage if it would be reinterpreted in C#.

```csharp
My pObj = new My();
for (int i = 0; i < 1000000; i++)
{
    var pBefore = pObj.m_pOther1;
    var p = new My();
    var pAfter = pObj.m_pOther1;
    pObj.m_pOther1 = p;
}

var ohWeak = WeakReference.Create(pObj);
pObj = null;
GC.Collect();
Debug.Assert(ohWeak.IsAlive == false);
```
