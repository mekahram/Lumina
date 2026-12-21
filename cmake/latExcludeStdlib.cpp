// Linked only into targets requesting the report-time fallback.
// A static library's client may compile this file in an older C++ mode.
namespace lat {
namespace detail {
void exclude_stdlib_from_report() noexcept;
}
}

__attribute__((constructor, no_instrument_function))
static void lat_configure_report() {
    lat::detail::exclude_stdlib_from_report();
}
