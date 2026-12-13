#pragma once
// Vector icon ids drawn by Gfx::icon (ADR-0003). New editor icons are added in M1.

namespace sc::ui {

enum class Icon : int {
    None = 0,
    // interface
    Plus, Minus, Close, Check, ChevLeft, ChevRight, ChevDown, ChevUp, ChevsLeft, ChevsRight, Search, Lock, Unlock,
    Sliders, Grid, List, Tag, Calendar, Trash, Pencil, Eye, EyeOff, Upload, Download, ArrowUp, ArrowDown, ArrowLeft,
    ArrowRight, Dots, WinMin, WinMax, WinRestore, WinClose, Shield, Info, Folder, Key, Clock, Archive, Monitor,
    Note, Flag, Diamond, Link, History, Filter, Grip, Resize, Approve, Return, Pin, Columns, Checklist, Plan,
    FileMd, Graph, Inbox, Copy, Repeat, Star, Users, User, Home, Target, Briefcase, Building, Hammer, Truck, Laptop,
    Heart, Book, Globe, Megaphone, Film, Music, Leaf, Sparkle, Coins, Cart, Plane, Wrench, Box, Phone, Bolt, Camera,
    Pulse, Feather, ListOrdered, HeaderFooter, Image, Stamp, Anchor, Layers,
    Count
};

}  // namespace sc::ui
