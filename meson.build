project('my_listener_app', 'cpp',
  version: '1.0',
  default_options: ['cpp_std=c++23'])

build_listener = get_option('build_listener')

boost_dep = dependency('boost', modules: ['system'], required: true)

sdbusplus_dep = dependency('sdbusplus', required: true)

if build_listener
  executable('listener', 'listener.cpp',
    dependencies: [boost_dep, sdbusplus_dep],
    install: true)
endif
