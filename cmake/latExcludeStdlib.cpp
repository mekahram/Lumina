// Linked only into targets requesting the report-time fallback.
namespace lat::detail {
void exclude_stdlib_from_report() noexcept;
}

__attribute__((constructor, no_instrument_function))
static void lat_configure_report() {
    lat::detail::exclude_stdlib_from_report();
}
