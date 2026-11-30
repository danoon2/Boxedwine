#!/usr/bin/env bash
set -e
automation_dir="$(cd -- "$(dirname -- "$0")" && pwd)"
boxedwine="${1:-$automation_dir/bin/boxedwine}"
graphics_profile="${2:-native-nvidia}"
java -cp "$automation_dir/bin/BoxedWineRunner.jar" boxedwine.org.PrepareFilesystem "$automation_dir/filesystem.properties" "$automation_dir/../automation-filesystems" "$automation_dir/fs"
exec java -jar "$automation_dir/bin/BoxedWineRunner.jar" -graphics-profile "$graphics_profile" -user-reg "$automation_dir/fs/user.reg" "$automation_dir/fs/fs.zip" "$automation_dir/scripts" "$boxedwine" -nosound -novideo
