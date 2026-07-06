//
// Copyright (C) 2026 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//

#include <gtest/gtest.h>
#include <libgsi/libgsi.h>
#include <string>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <android-base/file.h>

namespace android {
namespace gsi {

TEST(LibGsiTest, IsValidSlotName) {
    EXPECT_TRUE(IsValidSlotName("dsu"));
    EXPECT_TRUE(IsValidSlotName("dsu2"));
    EXPECT_TRUE(IsValidSlotName("dsu_test"));
    EXPECT_TRUE(IsValidSlotName("dsu-test"));
    EXPECT_TRUE(IsValidSlotName("dsu.test"));

    EXPECT_FALSE(IsValidSlotName(""));
    EXPECT_FALSE(IsValidSlotName("."));
    EXPECT_FALSE(IsValidSlotName(".."));
    EXPECT_FALSE(IsValidSlotName("booted"));
    EXPECT_FALSE(IsValidSlotName("active"));
    EXPECT_FALSE(IsValidSlotName("lp_names"));
    EXPECT_FALSE(IsValidSlotName("install_status"));
    EXPECT_FALSE(IsValidSlotName("one_shot_boot"));
    EXPECT_FALSE(IsValidSlotName("avb"));
    EXPECT_FALSE(IsValidSlotName("avb_enforce"));

    EXPECT_FALSE(IsValidSlotName("foo/bar"));
    EXPECT_FALSE(IsValidSlotName("foo@bar"));
    EXPECT_FALSE(IsValidSlotName("foo/bar.lock"));
    EXPECT_TRUE(IsValidSlotName("dsu.lock"));
}

TEST(LibGsiTest, IsGsiRunning) {
    // This test requires root to modify /metadata/gsi/dsu/booted
    if (getuid() != 0) {
        GTEST_SKIP() << "Skipping test that requires root";
    }

    std::string booted_path = kGsiBootedIndicatorFile;
    struct stat s;
    bool was_booted = (lstat(booted_path.c_str(), &s) == 0);
    std::string backup_path = booted_path + ".bak";

    if (was_booted) {
        ASSERT_EQ(rename(booted_path.c_str(), backup_path.c_str()), 0);
    }

    // Ensure it returns false when it doesn't exist
    EXPECT_FALSE(IsGsiRunning());

    // Ensure it returns false when it is a directory (the bug scenario)
    ASSERT_EQ(mkdir(booted_path.c_str(), 0755), 0);
    EXPECT_FALSE(IsGsiRunning());
    ASSERT_EQ(rmdir(booted_path.c_str()), 0);

    // Ensure it returns false when it is a symlink (even to a regular file)
    std::string temp_file = "/data/local/tmp/gsi_temp";
    int fd = open(temp_file.c_str(), O_CREAT | O_WRONLY, 0644);
    ASSERT_GE(fd, 0);
    close(fd);
    ASSERT_EQ(symlink(temp_file.c_str(), booted_path.c_str()), 0);
    EXPECT_FALSE(IsGsiRunning());
    ASSERT_EQ(unlink(booted_path.c_str()), 0);
    ASSERT_EQ(unlink(temp_file.c_str()), 0);

    // Ensure it returns true when it is a regular file
    fd = open(booted_path.c_str(), O_CREAT | O_WRONLY, 0644);
    ASSERT_GE(fd, 0);
    close(fd);
    EXPECT_TRUE(IsGsiRunning());
    ASSERT_EQ(unlink(booted_path.c_str()), 0);

    // Restore
    if (was_booted) {
        ASSERT_EQ(rename(backup_path.c_str(), booted_path.c_str()), 0);
    }
}

TEST(LibGsiTest, GetDsuMetadataKeyDir) {
    std::string slot = "test_slot";
    std::string default_dir = DefaultDsuMetadataKeyDir(slot);
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), default_dir);

    // Test that valid slot name with dots is accepted
    EXPECT_EQ(GetDsuMetadataKeyDir("slot..weird"), DefaultDsuMetadataKeyDir("slot..weird"));

    // Test that path traversal and Null Byte injection are rejected
    EXPECT_EQ(GetDsuMetadataKeyDir(std::string("slot/..\0", 8)), "");
    EXPECT_EQ(GetDsuMetadataKeyDir(std::string("slot/../\0", 9)), "");

    // Test with metadata_encryption_dir file
    if (access(DSU_METADATA_PREFIX, W_OK) != 0) {
        GTEST_SKIP() << "Skipping file tests that require write access to " << DSU_METADATA_PREFIX;
    }

    std::string dir_file = DsuMetadataKeyDirFile(slot);
    std::string parent_dir = android::base::Dirname(dir_file);
    struct stat st;
    bool parent_existed = (stat(parent_dir.c_str(), &st) == 0);
    if (!parent_existed) {
        ASSERT_EQ(mkdir(parent_dir.c_str(), 0755), 0);
    }
    struct ScopedCleanup {
        std::string file;
        std::string dir;
        bool dir_existed;
        ~ScopedCleanup() {
            unlink(file.c_str());
            if (!dir_existed) {
                rmdir(dir.c_str());
            }
        }
    } cleanup{dir_file, parent_dir, parent_existed};

    std::string valid_dir = "/metadata/vold/metadata_encryption/dsu/test_dir";
    ASSERT_TRUE(android::base::WriteStringToFile(valid_dir, dir_file));
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), valid_dir);

    // Test that trailing newline or whitespace is trimmed
    ASSERT_TRUE(android::base::WriteStringToFile(valid_dir + "\n", dir_file));
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), valid_dir);

    // Path traversal attempt should be rejected and fall back to default
    std::string traversal_dir = "/metadata/vold/metadata_encryption/dsu/../../key";
    ASSERT_TRUE(android::base::WriteStringToFile(traversal_dir, dir_file));
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), default_dir);

    // Null Byte injection in path should be rejected
    std::string null_traversal_dir = std::string(
            "/metadata/vold/metadata_encryption/dsu/slot/..\0/key", 51);
    ASSERT_TRUE(android::base::WriteStringToFile(null_traversal_dir, dir_file));
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), default_dir);

    // Path ending with "/.." should be rejected and fall back to default
    std::string trailing_dotdot_dir = "/metadata/vold/metadata_encryption/dsu/..";
    ASSERT_TRUE(android::base::WriteStringToFile(trailing_dotdot_dir, dir_file));
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), default_dir);

    // Path not starting with kDsuMetadataKeyDirPrefix should be rejected and fall back to default
    std::string invalid_prefix_dir = "/data/local/tmp/test_dir";
    ASSERT_TRUE(android::base::WriteStringToFile(invalid_prefix_dir, dir_file));
    EXPECT_EQ(GetDsuMetadataKeyDir(slot), default_dir);
}

} // namespace gsi
} // namespace android
